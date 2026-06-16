#pragma once
/// @file scheduler.hpp
/// @brief Scheduler — 独立的任务调度层。
///
/// 与 DAGExecutor 分离：Scheduler 负责决定"下一个执行哪个任务"，
/// DAGExecutor 负责"如何执行任务"（线程池提交、缓存检查、事件流）。
///
/// 调度策略（Phase 4 MVP）：
///   - 依赖计数法：每个 Task 记录剩余未完成的依赖数。
///   - 所有依赖满足后 → Ready 队列。
///   - 从 Ready 队列弹出 → 提交给 ThreadPool。
///   - 任务完成 → 遍历下游依赖，减计数。
///
/// 后续可扩展：
///   - 优先级反转检测
///   - 资源感知调度（GPU 任务 vs CPU 任务）
///   - 亲和性调度（同一数据源的任务绑定到同一线程）

#include "task.hpp"

#include <atomic>
#include <cstddef>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace openocean {
namespace runtime {

/// @brief 任务依赖图调度器。
///
/// 维护正向（dep → dependents）和反向（dependent → dep count）依赖关系，
/// 支持取消传播和失败传播。
class Scheduler {
public:
    /// @brief 回调：当任务变为 Ready 时通知 DAGExecutor。
    using ReadyCallback = std::function<void(TaskId)>;

    Scheduler() = default;

    // -------------------------------------------------------------------------
    // 图构建
    // -------------------------------------------------------------------------

    /// @brief 注册一个任务及其依赖列表。
    /// @param id 任务 ID。
    /// @param dependencies 该任务依赖的上游任务 ID 列表。
    void register_task(TaskId id, const std::vector<TaskId>& dependencies);

    /// @brief 清空所有依赖关系（为新运行准备）。
    void clear() noexcept;

    // -------------------------------------------------------------------------
    // 调度
    // -------------------------------------------------------------------------

    /// @brief 获取所有当前 Ready 的任务（依赖计数为 0）。
    /// @return Ready 任务的 ID 列表（调用后从就绪集合中移除）。
    [[nodiscard]] std::vector<TaskId> take_ready_tasks();

    /// @brief 标记一个任务已完成。
    /// 遍历该任务的下游依赖，递减其计数。
    /// 如果下游任务的计数变为 0，标记为 Ready 并通过回调通知。
    /// @param id 已完成的任务 ID。
    /// @param success 是否执行成功（用于失败传播）。
    /// @param on_ready 当某个下游任务变为 Ready 时的回调。
    void mark_completed(TaskId id, bool success, const ReadyCallback& on_ready);

    /// @brief 取消一个任务及其所有下游依赖。
    void mark_cancelled(TaskId id, const ReadyCallback& on_ready);

    // -------------------------------------------------------------------------
    // 查询
    // -------------------------------------------------------------------------

    /// @brief 尚未完成的任务数（包括 Pending/Ready/Running）。
    [[nodiscard]] std::size_t pending_count() const noexcept;

    /// @brief 当前 Ready 任务数。
    [[nodiscard]] std::size_t ready_count() const noexcept;

    /// @brief 是否所有任务已调度完毕。
    [[nodiscard]] bool all_done() const noexcept;

private:
    struct TaskInfo {
        std::vector<TaskId> dependencies;   ///< 上游依赖
        std::vector<TaskId> dependents;     ///< 下游依赖（反向边）
        std::atomic<int> remaining{0};      ///< 剩余未完成依赖数
        bool completed = false;
        bool failed = false;
    };

    mutable std::mutex mutex_;
    std::unordered_map<TaskId, TaskInfo> tasks_;
    std::vector<TaskId> ready_list_;
    std::atomic<std::size_t> completed_count_{0};
};

}  // namespace runtime
}  // namespace openocean
