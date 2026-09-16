/// @file cache_store.cpp
/// @brief FileCacheStore 实现 — 校验和保护 + 原子写入。
///
/// P0 修复：
///   - put() 使用 AtomicFileWriter 原子写入（避免中断留坏缓存）。
///   - 文件格式：4 字节 magic "OOC2" + 8 字节 XXH64 checksum + metadata + data。
///   - get() 读取时校验 magic + checksum，损坏返回 kCacheCorrupt。
///   - 路径组件消毒、无命令注入、exists/remove 无副作用保持不变。

#include "openocean/cache/cache_store.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>
#include <system_error>
#include <vector>

#include "openocean/io/json.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/resource/scope_guard.hpp"

#define XXH_INLINE_ALL
#include "xxhash.h"

namespace openocean {
namespace cache {

namespace {

// 文件头
static constexpr std::uint8_t kMagic[4] = {'O', 'O', 'C', '2'};  // OpenOcean Cache v2

/// @brief 消毒路径组件：替换危险字符为 '_'。
std::string sanitize_component(const std::string& input) {
    std::string result = input;
    std::replace_if(
        result.begin(), result.end(),
        [](char ch) {
            return ch == '/' || ch == '\\' || ch == ':' || ch == '.' || ch < 32 || ch > 126;
        },
        '_');
    if (result.empty()) result = "unnamed";
    return result;
}

bool file_exists(const std::string& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec) && !ec;
}

std::int64_t now_unix_millis() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

struct CacheFileInfo {
    std::filesystem::path path;
    std::uintmax_t size = 0;
    std::filesystem::file_time_type last_write_time{};
};

std::vector<CacheFileInfo> list_cache_files(const std::string& root_dir) {
    std::vector<CacheFileInfo> files;
    std::error_code ec;
    if (!std::filesystem::exists(root_dir, ec) || ec) return files;
    for (std::filesystem::recursive_directory_iterator it(root_dir, ec), end; !ec && it != end;
         it.increment(ec)) {
        std::error_code file_ec;
        if (!it->is_regular_file(file_ec) || file_ec || it->path().extension() != ".cache")
            continue;
        CacheFileInfo info;
        info.path = it->path();
        info.size = it->file_size(file_ec);
        if (file_ec) info.size = 0;
        info.last_write_time = it->last_write_time(file_ec);
        files.push_back(std::move(info));
    }
    return files;
}

void touch_file(const std::string& path) {
    std::error_code ec;
    std::filesystem::last_write_time(
        path, std::filesystem::file_time_type::clock::now() + std::chrono::seconds(1), ec);
}

void append_u64_le(std::vector<std::uint8_t>& buffer, std::uint64_t value) {
    std::array<std::uint8_t, 8> bytes{};
    for (int i = 0; i < 8; ++i) {
        bytes[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((value >> (i * 8)) & 0xFF);
    }
    buffer.insert(buffer.end(), bytes.begin(), bytes.end());
}

std::uint64_t read_u64_le(const std::uint8_t* data) {
    std::uint64_t value = 0;
    for (int i = 0; i < 8; ++i) {
        value |= static_cast<std::uint64_t>(data[i]) << (i * 8);
    }
    return value;
}

bool is_expired(const CacheEntry& entry, const CachePolicy& policy) {
    if (policy.ttl <= std::chrono::seconds::zero()) return false;
    if (entry.created_unix_millis <= 0) return true;
    const auto now = now_unix_millis();
    if (entry.created_unix_millis > now) return false;
    const auto age = now - entry.created_unix_millis;  // Both timestamps are positive and ordered.
    const auto whole_seconds = age / 1000;
    return whole_seconds > policy.ttl.count() ||
           (whole_seconds == policy.ttl.count() && age % 1000 != 0);
}

Result<CacheEntry> read_cache_file(const std::string& path, const CacheKey& key,
                                   const CachePolicy& policy) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return Result<CacheEntry>::Error(ErrorCode::kFileNotFound,
                                         "缓存未命中: " + key.to_string());
    }

    const auto end_pos = file.tellg();
    if (end_pos < 0) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt, "无法读取缓存文件大小: " + path);
    }
    const auto file_size = static_cast<std::size_t>(end_pos);
    file.seekg(0, std::ios::beg);

    // v2: magic(4) + checksum(8) + schema_version(8) + created_ms(8)
    //     + content_type_len(8) + producer_len(8) + content_type + producer + data
    if (file_size < 44) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                         "缓存文件过短（可能损坏）: " + path);
    }

    if (policy.max_entry_bytes == 0 || file_size > policy.max_entry_bytes)
        return Result<CacheEntry>::Error(
            ErrorCode::kResourceExhausted,
            "Cache file exceeds PerformancePolicy.cache_entry_bytes before allocation");
    std::array<std::uint8_t, 44> header{};
    if (!file.read(reinterpret_cast<char*>(header.data()), header.size()) ||
        std::memcmp(header.data(), kMagic, 4) != 0)
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt, "Invalid cache header");
    const auto stored_checksum = read_u64_le(header.data() + 4);
    const auto schema_version = read_u64_le(header.data() + 12);
    const auto created_unix_millis = read_u64_le(header.data() + 20);
    const auto content_type_size = read_u64_le(header.data() + 28);
    const auto producer_size = read_u64_le(header.data() + 36);
    const auto payload_size = file_size - 44;
    if (schema_version == 0 || schema_version > UINT32_MAX || created_unix_millis > INT64_MAX ||
        content_type_size > payload_size || producer_size > payload_size - content_type_size)
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                         "Invalid cache metadata lengths");
    XXH64_state_t hash;
    XXH64_reset(&hash, 0x4F50454E4F434541ULL);
    XXH64_update(&hash, header.data() + 12, header.size() - 12);
    auto read = [&](void* destination, std::size_t size) {
        auto* target = static_cast<char*>(destination);
        while (size) {
            const auto block = std::min(size, std::size_t{65536});
            if (!file.read(target, static_cast<std::streamsize>(block))) return false;
            XXH64_update(&hash, target, block);
            target += block;
            size -= block;
        }
        return true;
    };
    CacheEntry entry;
    entry.schema_version = static_cast<std::uint32_t>(schema_version);
    entry.created_unix_millis = static_cast<std::int64_t>(created_unix_millis);
    entry.content_type.resize(static_cast<std::size_t>(content_type_size));
    entry.producer.resize(static_cast<std::size_t>(producer_size));
    entry.data.resize(payload_size - content_type_size - producer_size);
    if (!read(entry.content_type.data(), entry.content_type.size()) ||
        !read(entry.producer.data(), entry.producer.size()) ||
        !read(entry.data.data(), entry.data.size()) ||
        file.peek() != std::char_traits<char>::eof() || XXH64_digest(&hash) != stored_checksum)
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                         "Cache checksum or exact length mismatch");
    if (is_expired(entry, policy)) {
        return Result<CacheEntry>::Error(ErrorCode::kFileNotFound,
                                         "缓存条目已过期: " + key.to_string());
    }
    return Result<CacheEntry>::Ok(std::move(entry));
}

}  // namespace

// =============================================================================
// CacheKey
// =============================================================================

// =============================================================================
// FileCacheStore
// =============================================================================

struct FileCacheStore::Index {
    bool loaded = false;
    std::uintmax_t staging_bytes = 0;
    std::size_t staging_writes = 0;
    std::uintmax_t bytes = 0;
    std::map<std::string, CacheFileInfo> files;
    std::set<std::pair<std::filesystem::file_time_type, std::string>> oldest;
};
Status FileCacheStore::reserve_capacity(const std::string& target, std::uintmax_t incoming) {
    // Caller owns publication_mutex_; filesystem work never owns mutex_.
    if (incoming > policy_.max_entry_bytes || (policy_.max_bytes && incoming > policy_.max_bytes))
        return Status::Error(ErrorCode::kResourceExhausted,
                             "Cache entry exceeds configured finite capacity");
    if (!index_->loaded) {
        const auto files = list_cache_files(root_dir_);
        std::lock_guard lock(mutex_);
        for (const auto& file : files) {
            const auto path = file.path.string();
            index_->files.emplace(path, file);
            index_->oldest.emplace(file.last_write_time, path);
            index_->bytes += file.size;
        }
        index_->loaded = true;
    }
    std::vector<std::string> victims;
    {
        std::lock_guard lock(mutex_);
        const auto existing = index_->files.find(target);
        const auto old_size = existing == index_->files.end() ? 0 : existing->second.size;
        auto bytes = index_->bytes - old_size;
        auto count = index_->files.size() + (existing == index_->files.end());
        auto exceeds = [&] {
            return (policy_.max_entries && count > policy_.max_entries) ||
                   (policy_.max_bytes &&
                    incoming >
                        policy_.max_bytes - std::min<std::uintmax_t>(policy_.max_bytes, bytes));
        };
        for (auto victim = index_->oldest.begin(); exceeds(); ++victim) {
            if (victim == index_->oldest.end())
                return Status::Error(ErrorCode::kResourceExhausted,
                                     "Cache capacity could not be reclaimed");
            if (victim->second == target) continue;
            victims.push_back(victim->second);
            bytes -= index_->files.at(victim->second).size;
            --count;
        }
    }
    for (const auto& path : victims) {
        std::error_code error;
        std::filesystem::remove(path, error);
        if (error)
            return Status::Error(ErrorCode::kIoError, "Cache eviction failed: " + error.message());
        std::lock_guard lock(mutex_);
        const auto found = index_->files.find(path);
        if (found != index_->files.end()) {
            index_->bytes -= found->second.size;
            index_->oldest.erase({found->second.last_write_time, path});
            index_->files.erase(found);
        }
    }
    return Status::Ok();
}
void FileCacheStore::remember_locked(const std::string& path, std::uintmax_t bytes) {
    const auto found = index_->files.find(path);
    if (found != index_->files.end()) {
        index_->bytes -= found->second.size;
        index_->oldest.erase({found->second.last_write_time, path});
    }
    const auto used = std::filesystem::file_time_type::clock::now();
    index_->files[path] = CacheFileInfo{path, bytes, used};
    index_->bytes += bytes;
    index_->oldest.emplace(used, path);
}

FileCacheStore::FileCacheStore(std::string root_dir, CachePolicy policy)
    : index_(std::make_shared<Index>()),
      root_dir_(std::move(root_dir)),
      policy_(std::move(policy)) {
    std::error_code ec;
    std::filesystem::create_directories(root_dir_, ec);
}

std::string FileCacheStore::key_to_path(const CacheKey& key) const {
    std::string safe = sanitize_component(key.node_name);
    std::string hex = key.fingerprint.to_hex();
    return root_dir_ + "/semantic_identity_v3/" + safe + "/" + hex.substr(0, 2) + "/" + hex +
           ".cache";
}

// ---------------------------------------------------------------------------
// put — 原子写入 + checksum
// ---------------------------------------------------------------------------

Status FileCacheStore::put(const CacheKey& key, const CacheEntry& entry) {
    auto path = key_to_path(key);

    const CacheEntry& stored = entry;
    if (stored.schema_version == 0) {
        return Status::Error(ErrorCode::kInvalidArgument, "缓存 schema_version 必须为正数", "cache",
                             {}, {}, "entry.schema_version",
                             "Use a positive cache entry schema version.");
    }
    const auto created =
        stored.created_unix_millis <= 0 ? now_unix_millis() : stored.created_unix_millis;

    // 创建父目录
    const auto dir = std::filesystem::path(path).parent_path();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        return Status::Error(ErrorCode::kIoError, "无法创建缓存目录: " + dir.string(), "cache", {},
                             {}, "root_dir", "Check cache root permissions and path validity.");
    }

    const auto size =
        44ULL + stored.content_type.size() + stored.producer.size() + stored.data.size();
    if (size > policy_.max_entry_bytes || (policy_.max_bytes && size > policy_.max_bytes))
        return Status::Error(ErrorCode::kResourceExhausted,
                             "Cache entry exceeds configured finite capacity");
    {
        std::lock_guard lock(mutex_);
        const auto staging_limit =
            policy_.max_bytes ? policy_.max_bytes : 512ULL * 1024ULL * 1024ULL;
        if (index_->staging_writes >= 8 ||
            size > staging_limit - std::min<std::uintmax_t>(staging_limit, index_->staging_bytes))
            return Status::Error(
                ErrorCode::kResourceExhausted,
                "Cache staging budget exhausted; computation may continue without caching");
        index_->staging_bytes += size;
        ++index_->staging_writes;
    }
    resource::ScopeGuard reservation([&]() noexcept {
        std::lock_guard lock(mutex_);
        index_->staging_bytes -= size;
        --index_->staging_writes;
    });
    std::vector<std::uint8_t> metadata;
    append_u64_le(metadata, stored.schema_version);
    append_u64_le(metadata, static_cast<std::uint64_t>(created));
    append_u64_le(metadata, stored.content_type.size());
    append_u64_le(metadata, stored.producer.size());
    XXH64_state_t hash;
    XXH64_reset(&hash, 0x4F50454E4F434541ULL);
    XXH64_update(&hash, metadata.data(), metadata.size());
    XXH64_update(&hash, stored.content_type.data(), stored.content_type.size());
    XXH64_update(&hash, stored.producer.data(), stored.producer.size());
    XXH64_update(&hash, stored.data.data(), stored.data.size());
    std::vector<std::uint8_t> header(kMagic, kMagic + 4);
    append_u64_le(header, XXH64_digest(&hash));
    header.insert(header.end(), metadata.begin(), metadata.end());
    // 使用 AtomicFileWriter 原子写入（temp → fsync → rename）
    resource::AtomicFileWriter writer(path);
    auto open_st = writer.open();
    if (!open_st.ok()) return open_st;

    auto status = writer.write(header.data(), header.size());
    if (status.ok()) status = writer.write(stored.content_type.data(), stored.content_type.size());
    if (status.ok()) status = writer.write(stored.producer.data(), stored.producer.size());
    if (status.ok()) status = writer.write(stored.data.data(), stored.data.size());
    if (!status.ok()) return status;
    std::lock_guard publication(publication_mutex_);
    status = reserve_capacity(path, size);
    if (!status.ok()) return status;
    status = writer.commit();
    if (writer.committed()) {
        std::lock_guard lock(mutex_);
        remember_locked(path, size);
    }
    return status;
}

// ---------------------------------------------------------------------------
// get — 读取 + 校验 magic + checksum
// ---------------------------------------------------------------------------

Result<CacheEntry> FileCacheStore::get(const CacheKey& key) {
    const auto path = key_to_path(key);
    // Atomic replacement lets readers verify either complete version. No index
    // registration lock is needed while allocating, reading or hashing payloads.
    auto result = read_cache_file(path, key, policy_);
    if (result.ok() && policy_.refresh_on_hit) {
        std::unique_lock lock(mutex_, std::try_to_lock);
        // Recency is advisory: never wait behind a large cache write to serve a hit.
        if (lock.owns_lock()) {
            const auto found = index_->files.find(path);
            if (found != index_->files.end()) remember_locked(path, found->second.size);
        }
        if (lock.owns_lock()) lock.unlock();
        touch_file(path);
    }
    return result;
}

Status FileCacheStore::remove(const CacheKey& key) {
    std::lock_guard publication(publication_mutex_);
    const auto path = key_to_path(key);
    std::error_code error;
    std::filesystem::remove(path, error);
    if (error)
        return Status::Error(ErrorCode::kIoError, "Cache removal failed: " + error.message());
    std::lock_guard lock(mutex_);
    if (index_->loaded) {
        const auto found = index_->files.find(path);
        if (found != index_->files.end()) {
            index_->bytes -= found->second.size;
            index_->oldest.erase({found->second.last_write_time, path});
            index_->files.erase(found);
        }
    }
    return Status::Ok();
}

bool FileCacheStore::exists(const CacheKey& key) const {
    const auto path = key_to_path(key);
    if (!file_exists(path)) return false;
    auto result = read_cache_file(path, key, policy_);
    if (result.ok() && policy_.refresh_on_hit) touch_file(path);
    return result.ok();
}

}  // namespace cache
}  // namespace openocean
