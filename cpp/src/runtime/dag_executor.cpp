/// @file dag_executor.cpp
/// @brief DagExecutor — 完整的 DAG 依赖调度实现。
///
/// 使用 Scheduler 进行依赖计数调度：
///   1. 注册所有节点及其依赖关系到 Scheduler
///   2. 初始就绪节点（入度为 0）通过 on_ready 回调提交到 ThreadPool
///   3. 节点完成后 mark_completed → Scheduler 递减下游入度 → 新就绪节点触发 on_ready
///   4. 所有节点完成或取消 → 返回统计结果

#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/runtime/scheduler.hpp"
#include "openocean/concurrency/thread_pool.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace openocean {
namespace runtime {

// =============================================================================
// execute — 主入口
// =============================================================================

ExecutionResult DagExecutor::execute(
    const SimpleExecutionPlan& plan,
    RunContext& ctx)
{
    ExecutionResult result;
    result.total_tasks = plan.nodes.size();
    if (plan.nodes.empty()) {
        result.all_succeeded = true;
        return result;
    }

    ctx.logger().info("DAG 执行开始: " + plan.workflow_name);

    // --- 1. Scheduler 注册所有任务及其依赖 ---
    Scheduler scheduler;

    // 保存执行回调
    std::unordered_map<TaskId, std::function<void()>> callbacks;
    for (const auto& pnode : plan.nodes) {
        scheduler.register_task(pnode.id, pnode.dependencies);
        callbacks[pnode.id] = pnode.execute;
    }

    // --- 2. 执行状态 ---
    concurrency::ThreadPool pool(concurrency::ThreadPoolOptions{.num_workers = 4});
    std::atomic<int> running{0};
    std::atomic<std::size_t> succeeded{0};
    std::atomic<std::size_t> failed{0};
    std::atomic<std::size_t> cancelled{0};
    std::mutex mtx;

    // on_ready 回调：当 Scheduler 判定某个任务就绪时，提交到线程池
    std::function<void(TaskId)> on_ready;
    on_ready = [&](TaskId id) {
        if (ctx.cancellation_token().is_cancelled()) {
            cancelled.fetch_add(1);
            scheduler.mark_cancelled(id, on_ready);
            return;
        }

        running.fetch_add(1, std::memory_order_release);
        const bool submitted = pool.submit_detached(concurrency::TaskPriority::kNormal,
            [&, id]() {
                auto& fn = callbacks[id];
                bool ok = false;
                try {
                    if (fn) fn();
                    ok = true;
                } catch (...) {
                    ok = false;
                }

                if (ok) succeeded.fetch_add(1, std::memory_order_relaxed);
                else    failed.fetch_add(1, std::memory_order_relaxed);

                // 通知 Scheduler：此任务完成 → 递减下游依赖 → 触发新 ready
                scheduler.mark_completed(id, ok, on_ready);
                running.fetch_sub(1, std::memory_order_release);
            });
        if (!submitted) {
            failed.fetch_add(1, std::memory_order_relaxed);
            running.fetch_sub(1, std::memory_order_release);
            scheduler.mark_completed(id, false, on_ready);
        }
    };

    // --- 3. 启动初始就绪任务 ---
    auto initial = scheduler.take_ready_tasks();
    for (auto id : initial) {
        on_ready(id);
    }

    // --- 4. 主轮询循环：等待所有任务完成 ---
    while (running.load(std::memory_order_acquire) > 0
           || !scheduler.all_done())
    {
        // 检查取消
        if (ctx.cancellation_token().is_cancelled()
            && running.load(std::memory_order_acquire) == 0) {
            break;
        }

        // 获取新就绪任务
        auto batch = scheduler.take_ready_tasks();
        for (auto id : batch) {
            on_ready(id);
        }

        // 避免忙等：短暂休眠
        if (batch.empty() && running.load(std::memory_order_acquire) > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    const bool idle = pool.wait_idle();
    (void)idle;

    // --- 5. 汇总结果 ---
    result.succeeded  = succeeded.load();
    result.failed     = failed.load();
    result.cancelled  = cancelled.load();
    result.all_succeeded = (result.failed == 0
                         && result.cancelled == 0
                         && result.succeeded == result.total_tasks);

    ctx.logger().info("DAG 执行完成: " + plan.workflow_name
                      + " (成功:" + std::to_string(result.succeeded)
                      + " 失败:" + std::to_string(result.failed)
                      + " 取消:" + std::to_string(result.cancelled) + ")");

    return result;
}

}  // namespace runtime
}  // namespace openocean
