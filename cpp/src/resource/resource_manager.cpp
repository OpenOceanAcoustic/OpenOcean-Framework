/// @file resource_manager.cpp
/// @brief ResourceManager 的实现 — 安全的资源生命周期管理。

#include "openocean/resource/resource_manager.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <random>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <iterator>

namespace openocean {
namespace resource {

namespace {

/// @brief 生成唯一临时目录名：前缀 + PID + 时间戳 + 计数器 + 随机数。
std::string make_temp_path(const std::string& prefix) {
    static std::atomic<int> counter{0};
    int id = counter.fetch_add(1, std::memory_order_relaxed);

#ifdef _WIN32
    auto pid = GetCurrentProcessId();
#else
    auto pid = getpid();
#endif
    auto ts = std::chrono::steady_clock::now().time_since_epoch().count();
    std::mt19937 rng(static_cast<unsigned>(ts));
    std::uniform_int_distribution<> dist(0, 9999);
    int rnd = dist(rng);

    auto tmp = std::filesystem::temp_directory_path();
    auto name = prefix
              + std::to_string(pid) + "_"
              + std::to_string(ts) + "_"
              + std::to_string(id) + "_"
              + std::to_string(rnd);
    return (tmp / name).string();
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

    std::string path = make_temp_path(prefix);
    std::error_code ec;
    if (!std::filesystem::create_directories(path, ec)) {
        // 创建失败：返回空字符串，记录诊断。
        // 调用方应检查结果并上报（M08 前保持返回空串兼容）。
        return {};
    }

    temp_dirs_.push_back(ManagedDir{path, false});
    return path;
}

void ResourceManager::mark_for_cleanup(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto directory = std::find_if(temp_dirs_.begin(), temp_dirs_.end(),
        [&path](const auto& item) { return item.path == path; });
    if (directory != temp_dirs_.end()) directory->can_clean = true;
}

// =============================================================================
// 清理
// =============================================================================

std::size_t ResourceManager::active_resource_count() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return temp_dirs_.size();
}

std::vector<std::filesystem::path> ResourceManager::managed_temp_directories() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::filesystem::path> paths;
    paths.reserve(temp_dirs_.size());
    std::transform(temp_dirs_.begin(), temp_dirs_.end(), std::back_inserter(paths),
        [](const auto& directory) { return std::filesystem::path(directory.path); });
    return paths;
}

void ResourceManager::cleanup() {
    std::lock_guard<std::mutex> lock(mutex_);

    auto it = std::remove_if(temp_dirs_.begin(), temp_dirs_.end(),
        [](const ManagedDir& dir) {
            if (dir.can_clean) {
                std::error_code ec;
                std::filesystem::remove_all(dir.path, ec);
                // P0 修复：清理失败不返回 true — 保留跟踪以便审计
                return !ec;  // 成功删除才移除跟踪
            }
            return false;
        });
    temp_dirs_.erase(it, temp_dirs_.end());
}

void ResourceManager::force_release_all() {
    std::lock_guard<std::mutex> lock(mutex_);

    for (const auto& dir : temp_dirs_) {
        std::error_code ec;
        std::filesystem::remove_all(dir.path, ec);
    }
    temp_dirs_.clear();
}

}  // namespace resource
}  // namespace openocean
