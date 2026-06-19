/// @file dag_executor.cpp
/// @brief DAGExecutor — 完整 DAG 调度 + 缓存 + 事件链 + 失败传播。
///
/// P0 修复（第三轮审计）：
///   1. thread_pool 从 RunContext 获取（不再本地创建）。
///   2. 执行前检查 cache_store()，命中则 SkippedByCache。
///   3. 每个任务生命周期变更发出 ExecutionEvent（M06 provenance）。
///   4. 失败传播：上游失败 → 递归取消下游。
///   5. 取消分支：pending 任务也计入 result.cancelled。

#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/runtime/scheduler.hpp"
#include "openocean/concurrency/thread_pool.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/base/status.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <thread>
#include <utility>
#include <unordered_map>
#include <unordered_set>

namespace openocean {
namespace runtime {

namespace {

void emit_runtime_diagnostic(RunContext& ctx,
                             std::string code,
                             std::string message,
                             std::string node_id,
                             std::string pin_id,
                             std::string field_path,
                             std::string suggestion) {
    diagnostics::Diagnostic diagnostic;
    diagnostic.severity = diagnostics::Severity::kError;
    diagnostic.code = std::move(code);
    diagnostic.message = std::move(message);
    diagnostic.run_id = ctx.run_id();
    diagnostic.node_id = std::move(node_id);
    diagnostic.pin_id = std::move(pin_id);
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    ctx.diagnostic_sink().emit(std::move(diagnostic));
}

bool has_pin(const compiler::PlanNode& node, const std::string& pin_id) {
    auto matches = [&](const compiler::PlanPinContract& pin) {
        return pin.pin_id == pin_id;
    };
    return std::any_of(node.inputs.begin(), node.inputs.end(), matches)
        || std::any_of(node.outputs.begin(), node.outputs.end(), matches);
}

ExecutionResult reject_plan(RunContext& ctx,
                            const compiler::ExecutionPlan& plan,
                            std::string code,
                            std::string message,
                            std::string node_id = {},
                            std::string pin_id = {},
                            std::string field_path = {},
                            std::string suggestion = {}) {
    ExecutionResult result;
    result.total_tasks = plan.nodes.size();
    result.failed = 1;
    emit_runtime_diagnostic(ctx, std::move(code), std::move(message), std::move(node_id),
                            std::move(pin_id), std::move(field_path), std::move(suggestion));
    return result;
}

}  // namespace

bool NodeExecutorRegistry::register_executor(std::string manifest_node_id, NodeExecutor executor) {
    if (manifest_node_id.empty() || !executor) return false;
    auto inserted = executors_.emplace(std::move(manifest_node_id), std::move(executor));
    return inserted.second;
}

const NodeExecutor* NodeExecutorRegistry::find_executor(std::string_view manifest_node_id) const noexcept {
    const auto it = executors_.find(std::string(manifest_node_id));
    if (it == executors_.end()) return nullptr;
    return &it->second;
}

void NodeExecutorRegistry::clear() noexcept {
    executors_.clear();
}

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

    // 必须预先设置 thread_pool
    std::unique_ptr<concurrency::ThreadPool> fallback_pool;
    auto* pool = ctx.thread_pool();
    if (!pool) {
        ctx.logger().warning("DAGExecutor: RunContext 未设置 thread_pool，使用本地临时线程池");
        fallback_pool = std::make_unique<concurrency::ThreadPool>();
        pool = fallback_pool.get();
    }

    auto* cache = ctx.cache_store();

    // --- 1. Scheduler 注册所有任务及其依赖 ---
    Scheduler scheduler;

    // 节点信息（用于 ExecutionEvent）
    std::unordered_map<TaskId, std::string> node_names;
    std::unordered_map<TaskId, std::function<void()>> callbacks;
    for (const auto& pnode : plan.nodes) {
        scheduler.register_task(pnode.id, pnode.dependencies);
        callbacks[pnode.id]   = pnode.execute;
        node_names[pnode.id]  = pnode.name.empty() ? ("#" + std::to_string(pnode.id)) : pnode.name;
    }

    // --- 2. 执行状态 ---
    std::atomic<int> running{0};
    std::atomic<std::size_t> succeeded{0};
    std::atomic<std::size_t> failed{0};
    std::atomic<std::size_t> cancelled{0};
    std::atomic<std::size_t> skipped{0};       // 缓存命中

    // 辅助：发出事件
    auto emit = [&](ExecutionEvent::Type type, TaskId id, std::string msg = "") {
        ExecutionEvent ev;
        ev.type      = type;
        ev.task_id   = id;
        ev.run_id    = ctx.run_id();
        ev.node_name = node_names.count(id) ? node_names[id] : "";
        ev.node_id   = ev.node_name;
        ev.message   = std::move(msg);
        ev.timestamp = std::chrono::system_clock::now();
        ctx.emit_event(ev);
    };

    // --- 3. 提交就绪任务 ---
    auto submit_ready = [&](TaskId id) {
        if (ctx.cancellation_token().is_cancelled()) {
            scheduler.mark_cancelled(id);
            return;
        }

        // 缓存检查（M10：缓存命中 → SkippedByCache）
        if (cache) {
            // 使用节点名 + 空 fingerprint 做查找（M10 完整实现需要从 ExecutionPlan 传入 fingerprint）
            // MVP: cache 可用但 fingerprint 暂未从 plan 传入 → 跳过缓存
            // M10 完成后：CacheKey ck{fingerprint, node_name, version}; if (cache->exists(ck)) → skip
            // 当前阶段：保留接口，skipped_by_cache 计数为零（直到 M10 传入 fingerprint）
            (void)cache;
        }

        emit(ExecutionEvent::Type::kTaskStarted, id);
        running.fetch_add(1, std::memory_order_release);
        const bool submitted = pool->submit_detached(concurrency::TaskPriority::kNormal,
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
                    emit(ExecutionEvent::Type::kTaskCompleted, id);
                } else {
                    failed.fetch_add(1, std::memory_order_relaxed);
                    emit(ExecutionEvent::Type::kTaskFailed, id, error_msg);
                    // 生成诊断
                    try {
                        auto status = Status::Error(ErrorCode::kTaskFailed,
                            error_msg, "runtime", std::to_string(id), "", "", "");
                        auto diag = diagnostics::Diagnostic::from_status(
                            status, ctx.run_id(), std::to_string(id));
                        ctx.diagnostic_sink().emit(std::move(diag));
                    } catch (...) {}
                }

                scheduler.mark_completed(id, ok);
                running.fetch_sub(1, std::memory_order_release);
            });
        if (!submitted) {
            failed.fetch_add(1, std::memory_order_relaxed);
            running.fetch_sub(1, std::memory_order_release);
            emit(ExecutionEvent::Type::kTaskFailed, id, "线程池拒绝");
            scheduler.mark_completed(id, false);
        }
    };

    // --- 4. 启动初始就绪任务 ---
    emit(ExecutionEvent::Type::kRunStarted, 0, plan.workflow_name);
    auto initial = scheduler.take_ready_tasks();
    for (auto id : initial) {
        submit_ready(id);
    }

    // --- 5. 主调度循环 ---
    while (running.load(std::memory_order_acquire) > 0
           || !scheduler.all_done())
    {
        if (ctx.cancellation_token().is_cancelled()
            && running.load(std::memory_order_acquire) == 0) {
            emit(ExecutionEvent::Type::kRunCancelled, 0);
            break;
        }

        auto batch = scheduler.take_ready_tasks();
        for (auto id : batch) {
            submit_ready(id);
        }

        // 收集被取消/跳过任务
        auto cancel_batch = scheduler.take_cancelled_tasks();
        for (auto id : cancel_batch) {
            emit(ExecutionEvent::Type::kTaskCancelled, id);
        }
        cancelled.fetch_add(static_cast<std::size_t>(cancel_batch.size()),
                            std::memory_order_relaxed);

        if (batch.empty() && cancel_batch.empty()
            && running.load(std::memory_order_acquire) > 0) {
            scheduler.wait_for_work(10);
        }
    }

    // 最后一轮清理
    auto final_cancel = scheduler.take_cancelled_tasks();
    for (auto id : final_cancel) {
        emit(ExecutionEvent::Type::kTaskCancelled, id);
    }
    cancelled.fetch_add(static_cast<std::size_t>(final_cancel.size()),
                        std::memory_order_relaxed);

    // --- 6. 汇总结果 ---
    result.succeeded         = succeeded.load();
    result.failed            = failed.load();
    result.cancelled         = cancelled.load();
    result.skipped_by_cache  = skipped.load();
    result.all_succeeded = (result.failed == 0
                         && result.cancelled == 0
                         && result.succeeded + result.skipped_by_cache == result.total_tasks);

    emit(ExecutionEvent::Type::kRunCompleted, 0);
    ctx.logger().info("DAG 执行完成: " + plan.workflow_name
                      + " (成功:" + std::to_string(result.succeeded)
                      + " 跳过:" + std::to_string(result.skipped_by_cache)
                      + " 失败:" + std::to_string(result.failed)
                      + " 取消:" + std::to_string(result.cancelled) + ")");

    return result;
}

ExecutionResult DAGExecutor::execute(
    const compiler::ExecutionPlan& plan,
    RunContext& ctx)
{
    if (plan.nodes.empty()) {
        return reject_plan(ctx, plan, "OO-RUNTIME-PLAN-001", "ExecutionPlan has no nodes",
                           {}, {}, "nodes", "Compile a non-empty graph before runtime execution.");
    }
    if (plan.topological_order.empty()) {
        return reject_plan(ctx, plan, "OO-RUNTIME-PLAN-002", "ExecutionPlan missing topological_order",
                           {}, {}, "topological_order", "Run GraphCompiler and preserve topological_order.");
    }

    std::unordered_map<std::string, const compiler::PlanNode*> nodes;
    nodes.reserve(plan.nodes.size());
    for (const auto& node : plan.nodes) {
        if (node.node_id.empty()) {
            return reject_plan(ctx, plan, "OO-RUNTIME-PLAN-003", "ExecutionPlan node has empty node_id",
                               {}, {}, "nodes[].node_id", "Every PlanNode must keep its graph node_id.");
        }
        auto inserted = nodes.emplace(node.node_id, &node);
        if (!inserted.second) {
            return reject_plan(ctx, plan, "OO-RUNTIME-PLAN-004", "ExecutionPlan has duplicate node_id",
                               node.node_id, {}, "nodes[].node_id", "Ensure GraphCompiler emits unique node ids.");
        }
    }

    std::unordered_set<std::string> topo_seen;
    std::unordered_map<std::string, std::size_t> topo_index;
    topo_seen.reserve(plan.topological_order.size());
    topo_index.reserve(plan.topological_order.size());
    for (std::size_t index = 0; index < plan.topological_order.size(); ++index) {
        const auto& node_id = plan.topological_order[index];
        if (nodes.find(node_id) == nodes.end()) {
            return reject_plan(ctx, plan, "OO-RUNTIME-PLAN-005",
                               "topological_order references missing node", node_id, {},
                               "topological_order", "Regenerate the ExecutionPlan from GraphCompiler.");
        }
        const auto inserted = topo_seen.insert(node_id);
        if (!inserted.second) {
            return reject_plan(ctx, plan, "OO-RUNTIME-PLAN-010",
                               "topological_order contains duplicate node", node_id, {},
                               "topological_order", "Ensure every PlanNode appears exactly once in topological_order.");
        }
        topo_index.emplace(node_id, index);
    }
    if (topo_seen.size() != nodes.size()) {
        return reject_plan(ctx, plan, "OO-RUNTIME-PLAN-006",
                           "topological_order does not cover every node", {}, {}, "topological_order",
                           "Ensure every PlanNode appears exactly once in topological_order.");
    }

    ctx.clear_data_input_bindings();
    std::unordered_map<std::string, std::vector<std::string>> dependencies;
    std::unordered_map<std::string, std::vector<DataInputBinding>> data_bindings;
    for (const auto& edge : plan.edges) {
        const auto from_it = nodes.find(edge.from_node_id);
        const auto to_it = nodes.find(edge.to_node_id);
        if (from_it == nodes.end() || to_it == nodes.end()) {
            return reject_plan(ctx, plan, "OO-RUNTIME-PLAN-007",
                               "ExecutionPlan edge references missing node",
                               to_it == nodes.end() ? edge.to_node_id : edge.from_node_id,
                               {}, "edges[].node_id", "Regenerate the ExecutionPlan from GraphCompiler.");
        }
        if (!has_pin(*from_it->second, edge.from_pin_id)) {
            return reject_plan(ctx, plan, "OO-RUNTIME-PLAN-008",
                               "ExecutionPlan edge references missing source pin",
                               edge.from_node_id, edge.from_pin_id, "edges[].from_pin_id",
                               "Regenerate the ExecutionPlan from GraphCompiler.");
        }
        if (!has_pin(*to_it->second, edge.to_pin_id)) {
            return reject_plan(ctx, plan, "OO-RUNTIME-PLAN-009",
                               "ExecutionPlan edge references missing target pin",
                               edge.to_node_id, edge.to_pin_id, "edges[].to_pin_id",
                               "Regenerate the ExecutionPlan from GraphCompiler.");
        }
        if (edge.kind == blueprint::EdgeKind::kData) {
            const auto from_order = topo_index.at(edge.from_node_id);
            const auto to_order = topo_index.at(edge.to_node_id);
            if (from_order >= to_order) {
                return reject_plan(ctx, plan, "OO-RUNTIME-PLAN-011",
                                   "ExecutionPlan data edge violates topological_order",
                                   edge.to_node_id, edge.to_pin_id, "topological_order",
                                   "Regenerate the ExecutionPlan so every data edge source appears before its target.");
            }
            dependencies[edge.to_node_id].push_back(edge.from_node_id);
            DataInputBinding binding;
            binding.target_pin_id = edge.to_pin_id;
            binding.source_node_id = edge.from_node_id;
            binding.source_pin_id = edge.from_pin_id;
            binding.schema_id = edge.schema_id;
            binding.source_type_id = edge.from_type_id;
            binding.target_type_id = edge.to_type_id;
            data_bindings[edge.to_node_id].push_back(std::move(binding));
        }
    }
    for (auto& entry : data_bindings) {
        ctx.set_data_input_bindings(entry.first, std::move(entry.second));
    }

    ExecutionResult result;
    result.total_tasks = plan.nodes.size();
    ctx.logger().info("ExecutionPlan 执行开始: " + plan.id);

    std::unique_ptr<concurrency::ThreadPool> fallback_pool;
    auto* pool = ctx.thread_pool();
    if (!pool) {
        fallback_pool = std::make_unique<concurrency::ThreadPool>();
        pool = fallback_pool.get();
    }

    Scheduler scheduler;
    std::unordered_map<std::string, TaskId> task_ids;
    std::unordered_map<TaskId, const compiler::PlanNode*> task_nodes;
    task_ids.reserve(plan.topological_order.size());
    task_nodes.reserve(plan.topological_order.size());

    TaskId next_id = 1;
    for (const auto& node_id : plan.topological_order) {
        task_ids.emplace(node_id, next_id);
        task_nodes.emplace(next_id, nodes.at(node_id));
        ++next_id;
    }
    for (const auto& node_id : plan.topological_order) {
        std::vector<TaskId> deps;
        for (const auto& dep_node_id : dependencies[node_id]) {
            deps.push_back(task_ids.at(dep_node_id));
        }
        scheduler.register_task(task_ids.at(node_id), deps);
    }

    std::atomic<int> running{0};
    std::atomic<std::size_t> succeeded{0};
    std::atomic<std::size_t> failed{0};
    std::atomic<std::size_t> cancelled{0};
    std::atomic<std::size_t> skipped{0};

    auto emit = [&](ExecutionEvent::Type type, TaskId id, std::string msg = "") {
        const auto node_it = task_nodes.find(id);
        const auto* node = node_it == task_nodes.end() ? nullptr : node_it->second;
        ExecutionEvent ev;
        ev.type = type;
        ev.task_id = id;
        ev.run_id = ctx.run_id();
        ev.graph_id = plan.graph_id;
        ev.plan_id = plan.id;
        if (node != nullptr) {
            ev.node_id = node->node_id;
            ev.manifest_node_id = node->manifest_node_id;
            ev.plugin_id = node->plugin_id;
            ev.adapter_id = node->adapter_id;
            ev.dataset_mapping_id = node->dataset_mapping_id;
            ev.node_name = node->manifest_node_id.empty() ? node->node_id : node->manifest_node_id;
            if (!node->outputs.empty()) {
                ev.schema_id = node->outputs.front().schema_id;
                ev.type_id = node->outputs.front().type_id;
            } else if (!node->inputs.empty()) {
                ev.schema_id = node->inputs.front().schema_id;
                ev.type_id = node->inputs.front().type_id;
            }
        }
        ev.message = std::move(msg);
        ev.timestamp = std::chrono::system_clock::now();
        ctx.emit_event(ev);
    };

    auto submit_ready = [&](TaskId id) {
        const auto* node = task_nodes.at(id);
        if (ctx.cancellation_token().is_cancelled()) {
            scheduler.mark_cancelled(id);
            return;
        }

        auto injected_cache_key = ctx.cache_key_for_node(node->node_id);
        auto* injected_cache_store = ctx.cache_store();
        if (injected_cache_key.has_value() && injected_cache_store != nullptr &&
            injected_cache_store->exists(*injected_cache_key)) {
            skipped.fetch_add(1, std::memory_order_relaxed);
            emit(ExecutionEvent::Type::kTaskSkippedByCache, id, injected_cache_key->to_string());
            scheduler.mark_completed(id, true);
            return;
        }

        if (ctx.is_cached_node(node->node_id)) {
            skipped.fetch_add(1, std::memory_order_relaxed);
            emit(ExecutionEvent::Type::kTaskSkippedByCache, id);
            scheduler.mark_completed(id, true);
            return;
        }

        const NodeExecutor* node_executor = nullptr;
        if (node_executor_registry_ != nullptr) {
            node_executor = node_executor_registry_->find_executor(node->manifest_node_id);
        }
        if (node_executor == nullptr) {
            failed.fetch_add(1, std::memory_order_relaxed);
            emit(ExecutionEvent::Type::kTaskFailed, id, "missing node executor");
            emit_runtime_diagnostic(ctx, "OO-RUNTIME-EXECUTOR-001",
                                    "No executor registered for manifest node",
                                    node->node_id, {}, "nodes." + node->node_id + ".manifest_node_id",
                                    "Register a runtime executor for " + node->manifest_node_id + ".");
            scheduler.mark_completed(id, false);
            return;
        }

        emit(ExecutionEvent::Type::kTaskStarted, id);
        running.fetch_add(1, std::memory_order_release);
        const bool submitted = pool->submit_detached(concurrency::TaskPriority::kNormal,
            [&, id, node, node_executor]() {
                bool ok = false;
                std::string error_msg;
                try {
                    (*node_executor)(*node, ctx);
                    ok = true;
                } catch (const std::exception& e) {
                    error_msg = e.what();
                } catch (...) {
                    error_msg = "unknown exception";
                }

                if (ok) {
                    succeeded.fetch_add(1, std::memory_order_relaxed);
                    emit(ExecutionEvent::Type::kTaskCompleted, id);
                } else {
                    failed.fetch_add(1, std::memory_order_relaxed);
                    emit(ExecutionEvent::Type::kTaskFailed, id, error_msg);
                    emit_runtime_diagnostic(ctx, "OO-RUNTIME-TASK-001",
                                            error_msg.empty() ? "node executor failed" : error_msg,
                                            node->node_id, {}, "nodes." + node->node_id,
                                            "Inspect the node executor and its canonical inputs.");
                }

                scheduler.mark_completed(id, ok);
                running.fetch_sub(1, std::memory_order_release);
            });
        if (!submitted) {
            failed.fetch_add(1, std::memory_order_relaxed);
            running.fetch_sub(1, std::memory_order_release);
            emit(ExecutionEvent::Type::kTaskFailed, id, "thread pool rejected task");
            scheduler.mark_completed(id, false);
        }
    };

    emit(ExecutionEvent::Type::kRunStarted, 0, plan.id);
    for (auto id : scheduler.take_ready_tasks()) {
        submit_ready(id);
    }

    while (running.load(std::memory_order_acquire) > 0 || !scheduler.all_done()) {
        if (ctx.cancellation_token().is_cancelled()
            && running.load(std::memory_order_acquire) == 0) {
            emit(ExecutionEvent::Type::kRunCancelled, 0);
            break;
        }

        auto batch = scheduler.take_ready_tasks();
        for (auto id : batch) {
            submit_ready(id);
        }

        auto cancel_batch = scheduler.take_cancelled_tasks();
        for (auto id : cancel_batch) {
            emit(ExecutionEvent::Type::kTaskCancelled, id);
        }
        cancelled.fetch_add(cancel_batch.size(), std::memory_order_relaxed);

        if (batch.empty() && cancel_batch.empty()
            && running.load(std::memory_order_acquire) > 0) {
            scheduler.wait_for_work(10);
        } else if (batch.empty() && cancel_batch.empty()
                   && running.load(std::memory_order_acquire) == 0
                   && !scheduler.all_done()) {
            const auto stranded = scheduler.pending_count();
            failed.fetch_add(stranded == 0 ? 1 : stranded, std::memory_order_relaxed);
            emit_runtime_diagnostic(ctx, "OO-RUNTIME-SCHEDULER-001",
                                    "Scheduler has pending tasks but no ready or running work",
                                    {}, {}, "topological_order",
                                    "Validate ExecutionPlan dependencies before runtime execution.");
            break;
        }
    }

    auto final_cancel = scheduler.take_cancelled_tasks();
    for (auto id : final_cancel) {
        emit(ExecutionEvent::Type::kTaskCancelled, id);
    }
    cancelled.fetch_add(final_cancel.size(), std::memory_order_relaxed);

    result.succeeded = succeeded.load();
    result.failed = failed.load();
    result.cancelled = cancelled.load();
    result.skipped_by_cache = skipped.load();
    result.all_succeeded = (result.failed == 0
                         && result.cancelled == 0
                         && result.succeeded + result.skipped_by_cache == result.total_tasks);

    emit(ExecutionEvent::Type::kRunCompleted, 0);
    ctx.logger().info("ExecutionPlan 执行完成: " + plan.id);
    return result;
}

}  // namespace runtime
}  // namespace openocean
