#pragma once
/// @file resource_manager.hpp
/// @brief ResourceManager — 统一管理运行时资源的生命周期。
///
/// 设计原则（来自基础设施设计评审 §9）：
///   - 所有资源必须有明确 owner。
///   - 运行取消、失败或异常退出时，负责清理可清理资源。
///   - 保留需要审计的运行产物（失败时不删除临时目录）。
///
/// 当前管理对象类型：
///   - 临时文件/目录（ScopedTempDir）
///
/// 文件、进程、插件包和共享数据面的生命周期分别由 AtomicFileWriter、
/// CommandRuntime/ProcessPool、SDK installer/HotReloadManager 和 SharedArtifactStore
/// 负责，避免 ResourceManager 保留未实现的第二套资源模型。

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "openocean/base/status.hpp"

namespace openocean {
namespace resource {

// =============================================================================
// 前向声明
// =============================================================================

class ScopedTempDir;
// =============================================================================
// ResourceManager — 运行时资源生命周期管理
// =============================================================================

/// @brief 管理与一次 Run 关联的所有资源。
///
/// 资源在 RunContext 创建时初始化，在 RunContext 销毁时自动释放。
/// 失败时保留审计所需资源，成功时清理临时资源。
///
/// 线程安全：内部使用互斥锁保护。
class ResourceManager {
public:
    ResourceManager() = default;

    // 禁止拷贝和移动（被 RunContext 独占）
    ResourceManager(const ResourceManager&) = delete;
    ResourceManager& operator=(const ResourceManager&) = delete;
    ResourceManager(ResourceManager&&) = delete;
    ResourceManager& operator=(ResourceManager&&) = delete;

    ~ResourceManager();

    // -------------------------------------------------------------------------
    // 临时目录管理
    // -------------------------------------------------------------------------

    /// @brief 创建一个托管临时目录。
    /// @param prefix 目录名前缀（如 "worker_"）。
    /// @return 临时目录的路径。
    /// @note 目录在当前系统临时目录下创建。
    [[nodiscard]] std::string create_temp_dir(const std::string& prefix = "oo_");

    /// @brief 标记一个临时目录为"可安全清理"。
    /// 通常在节点成功后调用。默认情况下失败节点的临时目录会被保留。
    void mark_for_cleanup(const std::string& path);

    // -------------------------------------------------------------------------
    // 统计
    // -------------------------------------------------------------------------

    /// @brief 当前活跃的托管资源数。
    [[nodiscard]] std::size_t active_resource_count() const noexcept;

    /// @brief Return a locked value snapshot of all currently managed directories.
    [[nodiscard]] std::vector<std::filesystem::path> managed_temp_directories() const;

    /// @brief 释放所有标记为可清理的临时资源。
    void cleanup();

    /// @brief 强制释放所有资源（忽略清理标记），仅在进程退出前使用。
    void force_release_all();

    /// Failed cleanup attempts; explicit failures retain their directory for retry.
    /// This is process-wide evidence, not a per-run ownership counter.
    [[nodiscard]] static std::uint64_t cleanup_failure_count() noexcept;
    /// Failure attempts owned by this manager/run, including failures later retried.
    [[nodiscard]] std::uint64_t failed_cleanup_count() const noexcept;
    /// Reports a still-owned failed directory; successful retry restores Ok.
    [[nodiscard]] Status cleanup_status() const;

private:
    struct ManagedDir {
        std::filesystem::path path;
        bool can_clean = false;  ///< 是否可安全清理
        bool cleanup_failed = false;
    };

    void cleanup_impl(bool force);
    // Cleanup serialization never blocks registry snapshots or new registration.
    std::mutex cleanup_mutex_;
    mutable std::mutex mutex_;
    std::vector<ManagedDir> temp_dirs_;
    std::atomic<std::uint64_t> cleanup_failures_{0};
    // 当前 ResourceManager 仅管理临时目录。
};

}  // namespace resource
}  // namespace openocean
