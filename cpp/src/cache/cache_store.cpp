/// @file cache_store.cpp
/// @brief FileCacheStore 实现 — 校验和保护 + 原子写入。
///
/// P0 修复：
///   - put() 使用 AtomicFileWriter 原子写入（避免中断留坏缓存）。
///   - 文件格式：4 字节 magic "OOC0" + 8 字节 XXH64 checksum + data。
///   - get() 读取时校验 magic + checksum，损坏返回 kCacheCorrupt。
///   - 路径组件消毒、无命令注入、exists/remove 无副作用保持不变。

#include "openocean/cache/cache_store.hpp"
#include "openocean/resource/atomic_file_writer.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#define XXH_INLINE_ALL
#include "xxhash.h"

namespace openocean {
namespace cache {

namespace {

// 文件头
static constexpr std::uint8_t kMagic[4] = {'O', 'O', 'C', '0'};  // OpenOcean Cache v0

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

bool create_directories(const std::string& path) {
#ifdef _WIN32
    std::string current;
    for (char ch : path) {
        current += ch;
        if (ch == '\\' || ch == '/') {
            if (!current.empty()) CreateDirectoryA(current.c_str(), nullptr);
        }
    }
    return CreateDirectoryA(path.c_str(), nullptr) != 0;
#else
    std::string current;
    for (char ch : path) {
        current += ch;
        if (ch == '/') {
            if (!current.empty()) mkdir(current.c_str(), 0755);
        }
    }
    return mkdir(path.c_str(), 0755) == 0;
#endif
}

bool file_exists(const std::string& path) {
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY));
#else
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
#endif
}

bool remove_file(const std::string& path) {
#ifdef _WIN32
    return DeleteFileA(path.c_str()) != 0;
#else
    return remove(path.c_str()) == 0;
#endif
}

/// @brief 计算数据的 XXH64 校验和。
std::uint64_t compute_checksum(const void* data, std::size_t size) {
    return XXH64(data, size, 0x4F50454E4F434541ULL);  // seed = "OpenOcean" ASCII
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
    create_directories(root_dir_);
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
    auto path = key_to_path(key);

    // 创建父目录
    std::string dir = path.substr(0, path.find_last_of("/\\"));
    create_directories(dir);

    // 构建文件内容：magic(4) + checksum(8) + data
    std::uint64_t checksum = compute_checksum(entry.data.data(), entry.data.size());
    std::vector<std::uint8_t> buffer;
    buffer.reserve(4 + 8 + entry.data.size());
    buffer.insert(buffer.end(), kMagic, kMagic + 4);
    for (int i = 0; i < 8; ++i) {
        buffer.push_back(static_cast<std::uint8_t>((checksum >> (i * 8)) & 0xFF));
    }
    buffer.insert(buffer.end(), entry.data.begin(), entry.data.end());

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
    auto path = key_to_path(key);

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return Result<CacheEntry>::Error(ErrorCode::kFileNotFound,
                                          "缓存未命中: " + key.to_string());
    }

    auto file_size = static_cast<std::size_t>(file.tellg());
    file.seekg(0, std::ios::beg);

    // 至少需要 12 字节（4 magic + 8 checksum）
    if (file_size < 12) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                          "缓存文件过短（可能损坏）: " + path);
    }

    // 读取头部
    std::uint8_t header[12];
    file.read(reinterpret_cast<char*>(header), 12);
    if (!file) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                          "无法读取缓存头部: " + path);
    }

    // 验证 magic
    if (std::memcmp(header, kMagic, 4) != 0) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                          "缓存文件 magic 不匹配: " + path);
    }

    // 读取存储的 checksum (little-endian)
    std::uint64_t stored_checksum = 0;
    for (int i = 0; i < 8; ++i) {
        stored_checksum |= static_cast<std::uint64_t>(header[4 + i]) << (i * 8);
    }

    // 读取数据
    std::size_t data_size = file_size - 12;
    CacheEntry entry;
    entry.data.resize(data_size);
    file.read(reinterpret_cast<char*>(entry.data.data()),
              static_cast<std::streamsize>(data_size));

    if (!file.good() && !file.eof()) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                          "缓存数据读取失败: " + path);
    }

    // 验证 checksum
    std::uint64_t actual_checksum = compute_checksum(entry.data.data(), entry.data.size());
    if (actual_checksum != stored_checksum) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                          "缓存校验和失败: " + key.to_string());
    }

    return Result<CacheEntry>::Ok(std::move(entry));
}

Status FileCacheStore::remove(const CacheKey& key) {
    remove_file(key_to_path(key));
    return Status::Ok();
}

bool FileCacheStore::exists(const CacheKey& key) const {
    return file_exists(key_to_path(key));
}

}  // namespace cache
}  // namespace openocean
