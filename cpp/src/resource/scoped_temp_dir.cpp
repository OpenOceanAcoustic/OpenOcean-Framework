/// @file scoped_temp_dir.cpp
/// @brief ScopedTempDir 的实现（使用 C 标准 + 平台 API，避免 std::filesystem 兼容性问题）。

#include "openocean/resource/scoped_temp_dir.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace openocean {
namespace resource {

// =============================================================================
// 平台工具函数
// =============================================================================

namespace {

/// @brief 生成随机目录名。
std::string make_temp_name(const std::string& prefix) {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<> dist(0, 15);
    const char hex[] = "0123456789abcdef";

    std::string suffix(8, '\0');
    for (int i = 0; i < 8; ++i) {
        suffix[i] = hex[dist(gen)];
    }

    // 获取临时目录
#ifdef _WIN32
    char tmp_buf[MAX_PATH];
    DWORD len = GetTempPathA(MAX_PATH, tmp_buf);
    std::string tmp(tmp_buf, len);
    // 确保末尾有分隔符
    if (!tmp.empty() && tmp.back() != '\\') tmp += '\\';
#else
    const char* tmp_env = std::getenv("TMPDIR");
    if (!tmp_env) tmp_env = "/tmp";
    std::string tmp = tmp_env;
    if (!tmp.empty() && tmp.back() != '/') tmp += '/';
#endif

    return tmp + prefix + suffix;
}

/// @brief 创建目录（跨平台）。
bool create_dir(const std::string& path) {
#ifdef _WIN32
    return CreateDirectoryA(path.c_str(), nullptr) != 0;
#else
    return mkdir(path.c_str(), 0700) == 0;
#endif
}

/// @brief 递归删除目录（跨平台）。
bool remove_dir_recursive(const std::string& dir_path) {
#ifdef _WIN32
    // Windows: 使用 SHFileOperation 或手动递归
    // 简化实现：使用 RemoveDirectory + 递归
    std::string search = dir_path + "\\*";
    WIN32_FIND_DATAA fd;
    HANDLE hFind = FindFirstFileA(search.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        // 目录为空或不存在，尝试直接删除
        return RemoveDirectoryA(dir_path.c_str()) != 0;
    }
    do {
        if (std::strcmp(fd.cFileName, ".") == 0
            || std::strcmp(fd.cFileName, "..") == 0) {
            continue;
        }
        std::string full = dir_path + "\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            remove_dir_recursive(full);
        } else {
            DeleteFileA(full.c_str());
        }
    } while (FindNextFileA(hFind, &fd));
    FindClose(hFind);
    return RemoveDirectoryA(dir_path.c_str()) != 0;
#else
    // POSIX: nftw 或手动递归
    DIR* dir = opendir(dir_path.c_str());
    if (!dir) return false;
    struct dirent* entry;
    while ((entry = readdir(dir)) != nullptr) {
        if (std::strcmp(entry->d_name, ".") == 0
            || std::strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        std::string full = dir_path + "/" + entry->d_name;
        struct stat st;
        if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            remove_dir_recursive(full);
        } else {
            remove(full.c_str());
        }
    }
    closedir(dir);
    return rmdir(dir_path.c_str()) == 0;
#endif
}

}  // namespace

// =============================================================================
// ScopedTempDir 构造与析构
// =============================================================================

ScopedTempDir::ScopedTempDir(const std::string& prefix) {
    path_ = make_temp_name(prefix);

    if (!create_dir(path_)) {
        throw std::runtime_error("无法创建临时目录: " + path_);
    }
    owns_ = true;
}

ScopedTempDir::~ScopedTempDir() {
    if (owns_ && !path_.empty()) {
        remove_dir_recursive(path_);
    }
}

ScopedTempDir::ScopedTempDir(ScopedTempDir&& other) noexcept
    : path_(std::move(other.path_))
    , owns_(other.owns_)
{
    other.owns_ = false;
}

ScopedTempDir& ScopedTempDir::operator=(ScopedTempDir&& other) noexcept {
    if (this != &other) {
        if (owns_ && !path_.empty()) {
            remove_dir_recursive(path_);
        }
        path_ = std::move(other.path_);
        owns_ = other.owns_;
        other.owns_ = false;
    }
    return *this;
}

std::string ScopedTempDir::release() noexcept {
    owns_ = false;
    return path_;
}

}  // namespace resource
}  // namespace openocean
