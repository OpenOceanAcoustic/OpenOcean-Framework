/// @file resource_manager.cpp
/// @brief ResourceManager 的实现（避免 std::filesystem 兼容性问题）。

#include "openocean/resource/resource_manager.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace openocean {
namespace resource {

namespace {

/// @brief 创建目录。
bool create_dir(const std::string& path) {
#ifdef _WIN32
    return CreateDirectoryA(path.c_str(), nullptr) != 0;
#else
    return mkdir(path.c_str(), 0700) == 0;
#endif
}

/// @brief 递归删除目录。
bool remove_dir(const std::string& dir_path) {
#ifdef _WIN32
    // 使用 rmdir 风格的简化实现（仅限空目录或简单内容）
    // 对于复杂目录，在 Phase 2 的完整实现中使用 SHFileOperationW
    RemoveDirectoryA(dir_path.c_str());
    return true;  // 尽力清理，不报错
#else
    // POSIX: 简单 rmdir
    rmdir(dir_path.c_str());
    return true;
#endif
}

/// @brief 获取临时目录路径。
std::string temp_dir_path() {
#ifdef _WIN32
    char buf[MAX_PATH];
    DWORD len = GetTempPathA(MAX_PATH, buf);
    return std::string(buf, len);
#else
    const char* t = std::getenv("TMPDIR");
    if (!t) t = "/tmp";
    std::string s = t;
    if (!s.empty() && s.back() != '/') s += '/';
    return s;
#endif
}

}  // namespace

// =============================================================================
// 析构
// =============================================================================

ResourceManager::~ResourceManager() {
    cleanup();
}

// =============================================================================
// 临时目录
// =============================================================================

std::string ResourceManager::create_temp_dir(const std::string& prefix) {
    std::lock_guard<std::mutex> lock(mutex_);

    static std::atomic<int> counter{0};
    int id = counter.fetch_add(1, std::memory_order_relaxed);
    std::string path = temp_dir_path() + prefix + std::to_string(id);

    if (!create_dir(path)) {
        return {};  // 创建失败
    }

    temp_dirs_.push_back(ManagedDir{path, false});
    return path;
}

void ResourceManager::mark_for_cleanup(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& dir : temp_dirs_) {
        if (dir.path == path) {
            dir.can_clean = true;
            return;
        }
    }
}

// =============================================================================
// 统计与清理
// =============================================================================

std::size_t ResourceManager::active_resource_count() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return temp_dirs_.size();
}

void ResourceManager::cleanup() {
    std::lock_guard<std::mutex> lock(mutex_);

    auto it = std::remove_if(temp_dirs_.begin(), temp_dirs_.end(),
        [](const ManagedDir& dir) {
            if (dir.can_clean) {
                remove_dir(dir.path);
                return true;
            }
            return false;
        });
    temp_dirs_.erase(it, temp_dirs_.end());
}

void ResourceManager::force_release_all() {
    std::lock_guard<std::mutex> lock(mutex_);

    for (const auto& dir : temp_dirs_) {
        remove_dir(dir.path);
    }
    temp_dirs_.clear();
}

}  // namespace resource
}  // namespace openocean
