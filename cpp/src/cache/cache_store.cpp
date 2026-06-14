/// @file cache_store.cpp
/// @brief FileCacheStore 和 CacheKey 的实现（无 std::filesystem 依赖）。

#include "openocean/cache/cache_store.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace openocean {
namespace cache {

namespace {

/// @brief 跨平台目录创建。
bool create_directories(const std::string& path) {
#ifdef _WIN32
    // 递归创建目录
    std::string current;
    for (char ch : path) {
        current += ch;
        if (ch == '\\' || ch == '/') {
            if (!current.empty()) {
                CreateDirectoryA(current.c_str(), nullptr);
            }
        }
    }
    CreateDirectoryA(path.c_str(), nullptr);
    return true;
#else
    // POSIX: mkdir -p
    std::string cmd = "mkdir -p \"" + path + "\"";
    return system(cmd.c_str()) == 0;
#endif
}

/// @brief 检查文件是否存在。
bool file_exists(const std::string& path) {
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES
            && !(attr & FILE_ATTRIBUTE_DIRECTORY));
#else
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
#endif
}

/// @brief 删除文件。
bool remove_file(const std::string& path) {
#ifdef _WIN32
    return DeleteFileA(path.c_str()) != 0;
#else
    return remove(path.c_str()) == 0;
#endif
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
    std::string hex = key.fingerprint.to_hex();
    // 路径：<root>/<node_name>/<前2个hex>/<完整hex>.cache
    std::string dir = root_dir_ + "/" + key.node_name + "/"
                    + hex.substr(0, 2);
    create_directories(dir);
    return dir + "/" + hex + ".cache";
}

Status FileCacheStore::put(const CacheKey& key, const CacheEntry& entry) {
    auto path = key_to_path(key);

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        return Status::Error(ErrorCode::kIoError, "无法写入缓存文件: " + path);
    }

    file.write(reinterpret_cast<const char*>(entry.data.data()),
               static_cast<std::streamsize>(entry.data.size()));
    file.close();

    if (!file.good()) {
        return Status::Error(ErrorCode::kIoError, "缓存文件写入不完整: " + path);
    }

    return Status::Ok();
}

Result<CacheEntry> FileCacheStore::get(const CacheKey& key) {
    auto path = key_to_path(key);

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return Result<CacheEntry>::Error(ErrorCode::kFileNotFound,
                                          "缓存未命中: " + key.to_string());
    }

    auto size = static_cast<std::size_t>(file.tellg());
    file.seekg(0, std::ios::beg);

    CacheEntry entry;
    entry.data.resize(size);
    file.read(reinterpret_cast<char*>(entry.data.data()),
              static_cast<std::streamsize>(size));
    file.close();

    if (!file.good() && !file.eof()) {
        return Result<CacheEntry>::Error(ErrorCode::kCacheCorrupt,
                                          "缓存文件读取失败: " + path);
    }

    return Result<CacheEntry>::Ok(std::move(entry));
}

Status FileCacheStore::remove(const CacheKey& key) {
    auto path = key_to_path(key);
    remove_file(path);
    return Status::Ok();  // 文件不存在也视为成功
}

bool FileCacheStore::exists(const CacheKey& key) const {
    return file_exists(key_to_path(key));
}

}  // namespace cache
}  // namespace openocean
