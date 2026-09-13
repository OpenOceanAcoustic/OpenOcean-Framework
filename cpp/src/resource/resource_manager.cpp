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
std::atomic<std::uint64_t> cleanup_failures{0};

bool remove_managed_directory(const std::filesystem::path& path) noexcept {
    try {
        std::error_code error;
        std::filesystem::remove_all(path, error);
        if (!error) return true;
    } catch (...) {
        // Filesystem traversal may allocate even through its error_code overload.
        // Preserve the owned path and let a later cleanup retry after pressure ends.
    }
    cleanup_failures.fetch_add(1, std::memory_order_relaxed);
    return false;
}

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
    auto name = prefix + std::to_string(pid) + "_" + std::to_string(ts) + "_" + std::to_string(id) +
                "_" + std::to_string(rnd);
    return (tmp / name).string();
}

}  // namespace

// =============================================================================
// 析构
// =============================================================================

ResourceManager::~ResourceManager() {
    try {
        cleanup();
    } catch (...) {
        cleanup_failures.fetch_add(1, std::memory_order_relaxed);
    }
}

std::uint64_t ResourceManager::cleanup_failure_count() noexcept {
    return cleanup_failures.load(std::memory_order_relaxed);
}

std::uint64_t ResourceManager::failed_cleanup_count() const noexcept {
    return cleanup_failures_.load(std::memory_order_relaxed);
}

Status ResourceManager::cleanup_status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto failed =
        std::find_if(temp_dirs_.begin(), temp_dirs_.end(),
                     [](const ManagedDir& directory) { return directory.cleanup_failed; });
    if (failed == temp_dirs_.end()) return Status::Ok();
    return Status::Error(ErrorCode::kIoError, "Managed temporary directory cleanup failed",
                         "resource.manager", {}, {}, failed->path.string(),
                         "Restore directory access or memory capacity and retry owned cleanup.");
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

    auto it = std::remove_if(temp_dirs_.begin(), temp_dirs_.end(), [this](ManagedDir& dir) {
        if (!dir.can_clean) return false;
        if (remove_managed_directory(dir.path)) return true;
        dir.cleanup_failed = true;
        cleanup_failures_.fetch_add(1, std::memory_order_relaxed);
        return false;
    });
    temp_dirs_.erase(it, temp_dirs_.end());
}

void ResourceManager::force_release_all() {
    std::lock_guard<std::mutex> lock(mutex_);

    const auto retained =
        std::remove_if(temp_dirs_.begin(), temp_dirs_.end(), [this](ManagedDir& dir) {
            dir.can_clean = true;
            if (remove_managed_directory(dir.path)) return true;
            dir.cleanup_failed = true;
            cleanup_failures_.fetch_add(1, std::memory_order_relaxed);
            return false;
        });
    temp_dirs_.erase(retained, temp_dirs_.end());
}

}  // namespace resource
}  // namespace openocean
