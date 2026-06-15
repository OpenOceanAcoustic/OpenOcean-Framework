/// @file cache_store.cpp
/// @brief FileCacheStore 和 CacheKey 的实现。
/// 安全：路径组件消毒、无命令注入、exists/remove 无副作用。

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

/// @brief 创建目录（仅 put 时调用，exists/get/remove 不调用）。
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
    // POSIX: 递归 mkdir（不使用 system()，避免命令注入）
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
    // 仅构造时创建根目录
    create_directories(root_dir_);
}

/// @brief 计算缓存文件路径（不创建目录，无副作用）。
std::string FileCacheStore::key_to_path(const CacheKey& key) const {
    std::string safe  = sanitize_component(key.node_name);
    std::string hex   = key.fingerprint.to_hex();
    return root_dir_ + "/" + safe + "/" + hex.substr(0, 2) + "/" + hex + ".cache";
}

Status FileCacheStore::put(const CacheKey& key, const CacheEntry& entry) {
    auto path = key_to_path(key);

    // put 时才创建父目录
    std::string dir = path.substr(0, path.find_last_of("/\\"));
    create_directories(dir);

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
    // get 不创建目录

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
    // remove 不创建目录
    remove_file(path);
    return Status::Ok();
}

bool FileCacheStore::exists(const CacheKey& key) const {
    // exists 不创建目录（无副作用）
    return file_exists(key_to_path(key));
}

}  // namespace cache
}  // namespace openocean
