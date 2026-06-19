/// @file cache_store.cpp
/// @brief FileCacheStore 实现 — 校验和保护 + 原子写入。
///
/// P0 修复：
///   - put() 使用 AtomicFileWriter 原子写入（避免中断留坏缓存）。
///   - 文件格式：4 字节 magic "OOC2" + 8 字节 XXH64 checksum + metadata + data。
///   - get() 读取时校验 magic + checksum，损坏返回 kCacheCorrupt。
///   - 路径组件消毒、无命令注入、exists/remove 无副作用保持不变。

#include "openocean/cache/cache_store.hpp"
#include "openocean/resource/atomic_file_writer.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <sstream>
#include <system_error>
#include <vector>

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
    for (auto& ch : result) {
        if (ch == '/' || ch == '\\' || ch == ':' ||
            ch == '.' || ch < 32 || ch > 126) {
            ch = '_';
        }
    }
    if (result.empty()) result = "unnamed";
    return result;
}

bool file_exists(const std::string& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec) && !ec;
}

bool remove_file(const std::string& path) {
    std::error_code ec;
    return std::filesystem::remove(path, ec) && !ec;
}

/// @brief 计算数据的 XXH64 校验和。
std::uint64_t compute_checksum(const void* data, std::size_t size) {
    return XXH64(data, size, 0x4F50454E4F434541ULL);  // seed = "OpenOcean" ASCII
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
    for (std::filesystem::recursive_directory_iterator it(root_dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code file_ec;
        if (!it->is_regular_file(file_ec) || file_ec || it->path().extension() != ".cache") continue;
        CacheFileInfo info;
        info.path = it->path();
        info.size = it->file_size(file_ec);
        if (file_ec) info.size = 0;
        info.last_write_time = it->last_write_time(file_ec);
        files.push_back(std::move(info));
    }
    return files;
}

bool same_path(const std::filesystem::path& lhs, const std::filesystem::path& rhs) {
    return lhs.lexically_normal().generic_string() == rhs.lexically_normal().generic_string();
}

void sort_oldest_first(std::vector<CacheFileInfo>& files) {
    std::sort(files.begin(), files.end(), [](const auto& lhs, const auto& rhs) {
        if (lhs.last_write_time == rhs.last_write_time) {
            return lhs.path.generic_string() < rhs.path.generic_string();
        }
        return lhs.last_write_time < rhs.last_write_time;
    });
}

Status enforce_capacity_policy(const std::string& root_dir,
                               const std::filesystem::path& target_path,
                               std::uintmax_t incoming_size,
                               const CachePolicy& policy) {
    if (policy.max_bytes > 0 && incoming_size > policy.max_bytes) {
        return Status::Error(ErrorCode::kResourceExhausted,
                             "缓存条目超过 max_bytes 策略限制",
                             "cache",
                             {},
                             {},
                             "policy.max_bytes",
                             "Reduce payload size or raise CachePolicy::max_bytes.");
    }

    auto files = list_cache_files(root_dir);
    std::uintmax_t total_size = 0;
    std::size_t entry_count = 0;
    for (const auto& file : files) {
        if (same_path(file.path, target_path)) continue;
        total_size += file.size;
        ++entry_count;
    }

    sort_oldest_first(files);
    auto evict_one = [&]() -> bool {
        for (const auto& file : files) {
            if (same_path(file.path, target_path)) continue;
            if (!std::filesystem::exists(file.path)) continue;
            std::error_code ec;
            std::filesystem::remove(file.path, ec);
            if (ec) continue;
            if (entry_count > 0) --entry_count;
            if (total_size >= file.size) {
                total_size -= file.size;
            } else {
                total_size = 0;
            }
            return true;
        }
        return false;
    };

    while (policy.max_entries > 0 && entry_count + 1 > policy.max_entries) {
        if (!evict_one()) {
            return Status::Error(ErrorCode::kResourceExhausted,
                                 "无法驱逐足够缓存条目以满足 max_entries",
                                 "cache",
                                 {},
                                 {},
                                 "policy.max_entries",
                                 "Check cache directory permissions or raise CachePolicy::max_entries.");
        }
        files = list_cache_files(root_dir);
        sort_oldest_first(files);
    }

    while (policy.max_bytes > 0 && total_size + incoming_size > policy.max_bytes) {
        if (!evict_one()) {
            return Status::Error(ErrorCode::kResourceExhausted,
                                 "无法驱逐足够缓存条目以满足 max_bytes",
                                 "cache",
                                 {},
                                 {},
                                 "policy.max_bytes",
                                 "Check cache directory permissions or raise CachePolicy::max_bytes.");
        }
        files = list_cache_files(root_dir);
        sort_oldest_first(files);
    }

    return Status::Ok();
}

void touch_file(const std::string& path) {
    std::error_code ec;
    std::filesystem::last_write_time(
        path,
        std::filesystem::file_time_type::clock::now() + std::chrono::seconds(1),
        ec);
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
    const auto age = now_unix_millis() - entry.created_unix_millis;
    return age < 0 ? false : age > std::chrono::duration_cast<std::chrono::milliseconds>(policy.ttl).count();
}

Result<CacheEntry> read_cache_file(const std::string& path,
                                   const CacheKey& key,
                                   const CachePolicy& policy) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return Result<CacheEntry>::Error(ErrorCode::kFileNotFound,
                                          "缓存未命中: " + key.to_string());
    }

    const auto end_pos = file.tellg();
    if (end_pos < 0) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                          "无法读取缓存文件大小: " + path);
    }
    const auto file_size = static_cast<std::size_t>(end_pos);
    file.seekg(0, std::ios::beg);

    // v2: magic(4) + checksum(8) + schema_version(8) + created_ms(8)
    //     + content_type_len(8) + producer_len(8) + content_type + producer + data
    if (file_size < 44) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                          "缓存文件过短（可能损坏）: " + path);
    }

    std::vector<std::uint8_t> bytes(file_size);
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file.good() && !file.eof()) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                          "缓存文件读取失败: " + path);
    }

    if (std::memcmp(bytes.data(), kMagic, 4) != 0) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                          "缓存文件 magic 不匹配: " + path);
    }

    const auto stored_checksum = read_u64_le(bytes.data() + 4);
    const auto schema_version = read_u64_le(bytes.data() + 12);
    const auto created_unix_millis = read_u64_le(bytes.data() + 20);
    const auto content_type_size = read_u64_le(bytes.data() + 28);
    const auto producer_size = read_u64_le(bytes.data() + 36);
    const auto payload_size = static_cast<std::uint64_t>(file_size - 44);
    if (content_type_size > payload_size || producer_size > payload_size - content_type_size) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                          "缓存 metadata 长度越界: " + path);
    }
    if (schema_version == 0 || schema_version > std::numeric_limits<std::uint32_t>::max()) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                          "缓存 schema_version 非法: " + path);
    }
    if (created_unix_millis > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                          "缓存 created_unix_millis 非法: " + path);
    }

    const auto* payload_begin = bytes.data() + 12;
    const auto payload_with_length_size = file_size - 12;
    const auto actual_checksum = compute_checksum(payload_begin, payload_with_length_size);
    if (actual_checksum != stored_checksum) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                          "缓存校验和失败: " + key.to_string());
    }

    CacheEntry entry;
    entry.schema_version = static_cast<std::uint32_t>(schema_version);
    entry.created_unix_millis = static_cast<std::int64_t>(created_unix_millis);
    const auto content_begin = bytes.data() + 44;
    entry.content_type.assign(reinterpret_cast<const char*>(content_begin),
                              static_cast<std::size_t>(content_type_size));
    const auto producer_begin = content_begin + content_type_size;
    entry.producer.assign(reinterpret_cast<const char*>(producer_begin),
                          static_cast<std::size_t>(producer_size));
    const auto data_begin = producer_begin + producer_size;
    entry.data.assign(data_begin, bytes.data() + bytes.size());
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

std::string CacheKey::to_string() const {
    std::ostringstream oss;
    oss << node_name << "@" << plugin_version << ":"
        << fingerprint.short_hex();
    return oss.str();
}

// =============================================================================
// FileCacheStore
// =============================================================================

FileCacheStore::FileCacheStore(std::string root_dir, CachePolicy policy)
    : root_dir_(std::move(root_dir))
    , policy_(std::move(policy))
{
    std::error_code ec;
    std::filesystem::create_directories(root_dir_, ec);
}

std::string FileCacheStore::key_to_path(const CacheKey& key) const {
    std::string safe = sanitize_component(key.node_name);
    std::string hex  = key.fingerprint.to_hex();
    return root_dir_ + "/" + safe + "/" + hex.substr(0, 2) + "/" + hex + ".cache";
}

// ---------------------------------------------------------------------------
// put — 原子写入 + checksum
// ---------------------------------------------------------------------------

Status FileCacheStore::put(const CacheKey& key, const CacheEntry& entry) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto path = key_to_path(key);

    CacheEntry stored = entry;
    if (stored.schema_version == 0) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "缓存 schema_version 必须为正数",
                             "cache",
                             {},
                             {},
                             "entry.schema_version",
                             "Use a positive cache entry schema version.");
    }
    if (stored.created_unix_millis <= 0) stored.created_unix_millis = now_unix_millis();

    // 创建父目录
    const auto dir = std::filesystem::path(path).parent_path();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        return Status::Error(ErrorCode::kIoError,
                             "无法创建缓存目录: " + dir.string(),
                             "cache",
                             {},
                             {},
                             "root_dir",
                             "Check cache root permissions and path validity.");
    }

    // 构建文件内容：
    // magic(4) + checksum(8) + schema_version(8) + created_ms(8)
    // + content_type_len(8) + producer_len(8) + content_type + producer + data
    std::vector<std::uint8_t> buffer;
    std::vector<std::uint8_t> payload;
    append_u64_le(payload, static_cast<std::uint64_t>(stored.schema_version));
    append_u64_le(payload, static_cast<std::uint64_t>(stored.created_unix_millis));
    append_u64_le(payload, static_cast<std::uint64_t>(stored.content_type.size()));
    append_u64_le(payload, static_cast<std::uint64_t>(stored.producer.size()));
    payload.insert(payload.end(), stored.content_type.begin(), stored.content_type.end());
    payload.insert(payload.end(), stored.producer.begin(), stored.producer.end());
    payload.insert(payload.end(), stored.data.begin(), stored.data.end());

    const auto checksum = compute_checksum(payload.data(), payload.size());
    buffer.insert(buffer.end(), kMagic, kMagic + 4);
    append_u64_le(buffer, checksum);
    buffer.insert(buffer.end(), payload.begin(), payload.end());

    auto policy_status = enforce_capacity_policy(root_dir_,
                                                 std::filesystem::path(path),
                                                 static_cast<std::uintmax_t>(buffer.size()),
                                                 policy_);
    if (!policy_status.ok()) return policy_status;

    // 使用 AtomicFileWriter 原子写入（temp → fsync → rename）
    resource::AtomicFileWriter writer(path);
    auto open_st = writer.open();
    if (!open_st.ok()) return open_st;

    auto write_st = writer.write(buffer.data(), buffer.size());
    if (!write_st.ok()) {
        writer.rollback();
        return write_st;
    }

    return writer.commit();
}

// ---------------------------------------------------------------------------
// get — 读取 + 校验 magic + checksum
// ---------------------------------------------------------------------------

Result<CacheEntry> FileCacheStore::get(const CacheKey& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto path = key_to_path(key);
    auto result = read_cache_file(path, key, policy_);
    if (result.ok() && policy_.refresh_on_hit) touch_file(path);
    return result;
}

Status FileCacheStore::remove(const CacheKey& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    remove_file(key_to_path(key));
    return Status::Ok();
}

bool FileCacheStore::exists(const CacheKey& key) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto path = key_to_path(key);
    if (!file_exists(path)) return false;
    auto result = read_cache_file(path, key, policy_);
    if (result.ok() && policy_.refresh_on_hit) touch_file(path);
    return result.ok();
}

}  // namespace cache
}  // namespace openocean
