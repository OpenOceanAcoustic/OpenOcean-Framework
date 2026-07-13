#pragma once
/// @file scheduler.hpp
/// @brief Scheduler — 独立的任务依赖调度器（Phase 4 基础设施）。
///
/// 与 DAGExecutor 分离：Scheduler 负责决定"下一个执行哪个任务"，
/// DAGExecutor 负责"如何执行任务"（线程池提交、缓存检查、事件流）。
///
/// 调度策略（依赖计数法）：
///   - 每个 Task 记录剩余未完成的依赖数（remaining）。
///   - register_task 构建正向/反向依赖边。
///   - 所有依赖满足后 → ready_list_（入度为 0）。
///   - DAGExecutor 通过 take_ready_tasks() 获取就绪任务并提交。
///   - 任务完成后 mark_completed → 递减下游依赖，新就绪任务入队。
///
/// 失败传播（设计评审 §8 + §20.1）：
///   - 上游失败 → 下游递归取消（mark_cancelled）。
///   - 被取消的下游任务通过 take_cancelled_tasks() 回收。
///   - DAGExecutor 在结果中统计 cancelled 计数。
///
/// 后续可扩展：
///   - 优先级反转检测
///   - 资源感知调度（GPU 任务 vs CPU 任务）
///   - 亲和性调度（同一数据源的任务绑定到同一线程）

#include "task.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace openocean {
namespace runtime {

/// @brief 任务依赖图调度器。
///
/// 维护正向（dep → dependents）和反向（dependent → dep count）依赖关系，
/// 支持取消传播和失败传播。
///
/// 线程安全：所有公开方法均持有 mutex_。
class Scheduler {
public:
    Scheduler() = default;

    // -------------------------------------------------------------------------
    // 图构建
    // -------------------------------------------------------------------------

    /// @brief 注册一个任务及其依赖列表。
    /// @param id 任务 ID。
    /// @param dependencies 该任务依赖的上游任务 ID 列表。
    /// 如果依赖列表为空，任务立即进入 ready_list_。
    void register_task(TaskId id, const std::vector<TaskId>& dependencies);

    /// @brief 清空所有依赖关系（为新运行准备）。
    void clear() noexcept;

    // -------------------------------------------------------------------------
    // 调度（Executor 调用的接口）
    // -------------------------------------------------------------------------

    /// @brief 获取所有当前 Ready 的任务（依赖计数为 0）。
    /// @return Ready 任务的 ID 列表（调用后从就绪集合中移除）。
    /// 如果列表非空但 Executor 暂时无法处理，任务不会丢失——
    /// 下次调用 take_ready_tasks() 会再次返回。
    [[nodiscard]] std::vector<TaskId> take_ready_tasks();

    /// @brief 标记一个任务已完成。
    ///
    /// 遍历该任务的下游依赖，递减其 remaining 计数。
    /// 如果下游任务的计数变为 0，标记为 Ready（加入 ready_list_），
    /// 并通过 cv_ 通知等待中的 Executor。
    ///
    /// 如果 success=false（任务执行失败），触发失败传播：
    ///   递归调用 mark_cancelled 取消所有下游任务。
    ///
    /// @param id 已完成的任务 ID。
    /// @param success 是否执行成功。
    void mark_completed(TaskId id, bool success);

    /// @brief 取消一个任务及其所有下游依赖（递归）。
    ///
    /// 被取消的任务加入 cancelled_list_，供 Executor 通过 take_cancelled_tasks() 回收。
    ///
    /// @param id 要取消的任务 ID。
    void mark_cancelled(TaskId id);

    /// @brief 获取所有被取消/跳过的任务 ID。
    /// @return 被取消的任务 ID 列表（调用后清空内部列表）。
    [[nodiscard]] std::vector<TaskId> take_cancelled_tasks();

    // -------------------------------------------------------------------------
    // 查询
    // -------------------------------------------------------------------------

    /// @brief 尚未完成的任务数（包括 Pending/Ready/Running）。
    [[nodiscard]] std::size_t pending_count() const noexcept;

    /// @brief 当前 Ready 任务数。
    [[nodiscard]] std::size_t ready_count() const noexcept;

    /// @brief 是否所有任务已调度完毕（无 Pending/Running/Ready 任务）。
    [[nodiscard]] bool all_done() const noexcept;

    /// @brief Return true only when unfinished tasks have no runnable or cancellable work.
    ///
    /// The ready/cancelled queues are inspected under the scheduler lock so an executor cannot
    /// misclassify work published by a worker at the completion boundary as a dependency deadlock.
    [[nodiscard]] bool is_stranded(std::size_t active_workers) const noexcept;

    /// @brief 等待新任务就绪或超时。
    /// @param timeout_ms 最大等待毫秒数。
    /// @return true 如果有新就绪任务或取消任务，false 如果超时。
    bool wait_for_work(int timeout_ms);

private:
    /// @brief 内部：取消一个任务及其所有下游（递归），不获取锁。
    void cancel_downstream_locked(TaskId id);

    struct TaskInfo {
        std::vector<TaskId> dependencies;   ///< 上游依赖
        std::vector<TaskId> dependents;     ///< 下游依赖（反向边）
        std::atomic<int> remaining{0};      ///< 剩余未完成依赖数
        bool completed = false;
        bool failed = false;
    };

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::unordered_map<TaskId, TaskInfo> tasks_;
    std::vector<TaskId> ready_list_;
    std::vector<TaskId> cancelled_list_;
    std::atomic<std::size_t> completed_count_{0};
};

}  // namespace runtime
}  // namespace openocean
