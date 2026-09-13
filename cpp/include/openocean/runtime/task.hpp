#pragma once
/// @file task.hpp
/// @brief Task — DAG Runtime 的执行任务和状态机。

#include <cstdint>
#include <functional>
#include <string>

namespace openocean {
namespace runtime {

// =============================================================================
// TaskId — 任务唯一标识
// =============================================================================

/// @brief 任务在单次运行中的唯一标识符。
using TaskId = std::uint64_t;

// =============================================================================
// TaskState — 任务状态机
// =============================================================================

/// @brief 任务生命周期状态（来自基础设施设计评审 §20.1）。
///
/// 状态转移：
/// @code
///   Pending → Ready → Running → Succeeded
///                          | → Failed
///                          | → Cancelled
///                          | → SkippedByCache
/// @endcode
enum class TaskState : int {
    kPending = 0,         ///< 等待依赖满足
    kReady = 1,           ///< 所有依赖满足，等待调度
    kRunning = 2,         ///< 正在执行
    kSucceeded = 3,       ///< 执行成功
    kFailed = 4,          ///< 执行失败
    kCancelled = 5,       ///< 被取消
    kSkippedByCache = 6,  ///< 缓存命中，跳过执行
    kPaused = 7,
};

/// @brief 返回状态的可读字符串。
[[nodiscard]] const char* to_string(TaskState state) noexcept;

// =============================================================================
// Task — 执行任务
// =============================================================================

/// @brief 由 ExecutionPlan 中的 PlanNode 展开后的可执行任务。
///
/// 包含执行函数和元数据。任务对象将在 ObjectPool 中复用。
struct Task {
    TaskId id = 0;          ///< 唯一 ID
    std::string node_name;  ///< 对应节点的显示名称
    TaskState state = TaskState::kPending;
    std::function<void()> execute;     ///< 执行体（由运行时注入）
    std::size_t dependency_count = 0;  ///< 剩余未完成的依赖数

    /// @brief reset 钩子（供 ObjectPool 复用）。
    void reset() noexcept {
        id = 0;
        node_name.clear();
        state = TaskState::kPending;
        execute = nullptr;
        dependency_count = 0;
    }
};

}  // namespace runtime
}  // namespace openocean
