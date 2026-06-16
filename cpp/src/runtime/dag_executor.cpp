/// @file dag_executor.cpp
/// @brief DAGExecutor — 完整的 DAG 依赖调度实现。
///
/// 架构（P0 修复后）：
///   1. Scheduler 管理依赖图 + 就绪队列 + 取消队列，通过 cv_ 通知 Executor。
///   2. Executor 通过 take_ready_tasks() 获取就绪任务，提交到 ThreadPool。
///   3. 任务完成后 mark_completed(success) → Scheduler 递减下游依赖。
///      - 成功：下游依赖计数 -1 → 归零时加入 ready_list_。
///      - 失败：递归取消所有下游（标记为 cancelled）。
///   4. 所有节点完成或取消 → 返回统计结果。
///
/// 设计评审 §8 失败传播：
///   - 上游失败 → 下游跳过（通过 cancel_downstream_locked 实现）。
///   - 被取消的任务计入 result.cancelled。

#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/runtime/scheduler.hpp"
#include "openocean/concurrency/thread_pool.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/base/status.hpp"

#include <atomic>
#include <functional>
#include <thread>
#include <unordered_map>

namespace openocean {
namespace runtime {

// =============================================================================
// execute — 主入口
// =============================================================================

ExecutionResult DAGExecutor::execute(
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

    // --- 3. 提交就绪任务到线程池 ---
    auto submit_ready = [&](TaskId id) {
        if (ctx.cancellation_token().is_cancelled()) {
            // 整体运行被取消 → 通过 Scheduler 递归取消该任务及其下游
            // 取消计数统一由 take_cancelled_tasks() 汇总，避免重复统计
            scheduler.mark_cancelled(id);
            return;
        }

        running.fetch_add(1, std::memory_order_release);
        const bool submitted = pool.submit_detached(concurrency::TaskPriority::kNormal,
            [&, id]() {
                bool ok = false;
                std::string error_msg;
                try {
                    auto& fn = callbacks[id];
                    if (fn) fn();
                    ok = true;
                } catch (const std::exception& e) {
                    error_msg = e.what();
                    ok = false;
                } catch (...) {
                    error_msg = "未知异常";
                    ok = false;
                }

                if (ok) {
                    succeeded.fetch_add(1, std::memory_order_relaxed);
                } else {
                    failed.fetch_add(1, std::memory_order_relaxed);
                    // 生成异常诊断（M06 provenance 要求）
                    try {
                        auto status = Status::Error(ErrorCode::kInternal,
                            "任务 #" + std::to_string(id) + " 异常: " + error_msg);
                        auto diag = diagnostics::Diagnostic::from_status(
                            status, ctx.run_id(), std::to_string(id));
                        ctx.diagnostic_sink().emit(std::move(diag));
                    } catch (...) {
                        // 诊断写入失败不影响执行流程
                    }
                }

                // 通知 Scheduler：此任务完成 → 递减下游依赖 → 新就绪任务入队
                scheduler.mark_completed(id, ok);
                running.fetch_sub(1, std::memory_order_release);
            });
        if (!submitted) {
            failed.fetch_add(1, std::memory_order_relaxed);
            running.fetch_sub(1, std::memory_order_release);
            scheduler.mark_completed(id, false);
        }
    };

    // --- 4. 启动初始就绪任务 ---
    auto initial = scheduler.take_ready_tasks();
    for (auto id : initial) {
        submit_ready(id);
    }

    // --- 5. 主调度循环：等待就绪任务或取消 ---
    while (running.load(std::memory_order_acquire) > 0
           || !scheduler.all_done())
    {
        // 检查用户取消
        if (ctx.cancellation_token().is_cancelled()
            && running.load(std::memory_order_acquire) == 0) {
            break;
        }

        // 获取新就绪任务并提交
        auto batch = scheduler.take_ready_tasks();
        for (auto id : batch) {
            submit_ready(id);
        }

        // 收集被取消/跳过的任务
        auto cancelled_batch = scheduler.take_cancelled_tasks();
        cancelled.fetch_add(static_cast<std::size_t>(cancelled_batch.size()),
                            std::memory_order_relaxed);

        // 条件变量等待（替代忙等 sleep），有新就绪任务或取消时立即唤醒
        if (batch.empty() && cancelled_batch.empty()
            && running.load(std::memory_order_acquire) > 0) {
            scheduler.wait_for_work(10);  // 最多等 10ms
        }
    }

    const bool idle = pool.wait_idle();
    (void)idle;

    // 最后一轮：收集残留的取消任务
    auto final_cancelled = scheduler.take_cancelled_tasks();
    cancelled.fetch_add(static_cast<std::size_t>(final_cancelled.size()),
                        std::memory_order_relaxed);

    // --- 6. 汇总结果 ---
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
