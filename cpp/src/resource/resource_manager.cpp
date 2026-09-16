/// @file resource_manager.cpp
/// @brief ResourceManager 的实现 — 安全的资源生命周期管理。

#include "openocean/resource/resource_manager.hpp"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <iterator>
#include <string>

#include "openocean/io/path_encoding.hpp"
#include "openocean/resource/scoped_temp_dir.hpp"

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
    try {
        ScopedTempDir directory(prefix);
        const auto native_path = io::path_from_utf8(directory.path());
        std::lock_guard<std::mutex> lock(mutex_);
        temp_dirs_.push_back(ManagedDir{native_path, false});
        try {
            return directory.release();
        } catch (...) {
            temp_dirs_.pop_back();
            throw;
        }
    } catch (const std::exception&) {
        // The RAII owner cleans an unregistered allocation. Preserve the legacy
        // empty result on creation failure; no path can escape the temp root.
        return {};
    }
}

void ResourceManager::mark_for_cleanup(const std::string& path) {
    const auto native_path = io::path_from_utf8(path);
    std::lock_guard<std::mutex> lock(mutex_);
    const auto directory =
        std::find_if(temp_dirs_.begin(), temp_dirs_.end(),
                     [&native_path](const auto& item) { return item.path == native_path; });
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

void ResourceManager::cleanup() { cleanup_impl(false); }

void ResourceManager::force_release_all() { cleanup_impl(true); }

void ResourceManager::cleanup_impl(bool force) {
    // Serialize removals, not observations. Creators only append while this
    // operation owns the cleanup gate, so captured indices remain stable.
    std::lock_guard<std::mutex> operation(cleanup_mutex_);
    std::vector<ManagedDir> candidates;
    std::vector<unsigned char> results;
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        candidates = temp_dirs_;
        results.resize(candidates.size(), 0);
    } catch (...) {
        // Snapshot allocation failure must retain ownership and remain visible
        // without attempting filesystem work while the registry is locked.
        std::lock_guard<std::mutex> lock(mutex_);
        bool retained = false;
        for (auto& directory : temp_dirs_) {
            if (!force && !directory.can_clean) continue;
            directory.can_clean = true;
            directory.cleanup_failed = true;
            retained = true;
        }
        if (retained) {
            cleanup_failures.fetch_add(1, std::memory_order_relaxed);
            cleanup_failures_.fetch_add(1, std::memory_order_relaxed);
        }
        return;
    }
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        if (!force && !candidates[i].can_clean) continue;
        results[i] = remove_managed_directory(candidates[i].path) ? 1 : 2;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (std::size_t i = 0; i < results.size(); ++i) {
        if (results[i] != 2) continue;
        temp_dirs_[i].can_clean = true;
        temp_dirs_[i].cleanup_failed = true;
        cleanup_failures_.fetch_add(1, std::memory_order_relaxed);
    }
    std::size_t index = 0;
    const auto retained =
        std::remove_if(temp_dirs_.begin(), temp_dirs_.end(), [&results, &index](const ManagedDir&) {
            const auto current = index++;
            return current < results.size() && results[current] == 1;
        });
    temp_dirs_.erase(retained, temp_dirs_.end());
}

}  // namespace resource
}  // namespace openocean
