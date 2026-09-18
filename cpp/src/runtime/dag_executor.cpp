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

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "openocean/cache/cache_store.hpp"
#include "openocean/concurrency/thread_pool.hpp"
#include "openocean/debug/watch_capture.hpp"
#include "openocean/resource/scope_guard.hpp"
#include "openocean/runtime/blueprint_language_runtime.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/runtime/scheduler.hpp"
#include "runtime_activation_diagnostics.hpp"
#include "runtime_cache.hpp"
#include "runtime_input_binding.hpp"
#include "runtime_snapshot.hpp"

namespace openocean::runtime {
namespace detail {}
using namespace detail;
namespace {
struct SchedulerTraceState {
    std::size_t ready_count = 0;
    std::size_t pending_count = 0;
    int running_count = 0;

    [[nodiscard]] bool operator==(const SchedulerTraceState&) const noexcept = default;
};

void record_scheduler_batch_trace(RunContext& ctx, std::size_t ready_count,
                                  std::size_t pending_count, int running_count,
                                  std::optional<SchedulerTraceState>& previous) {
    if (!ctx.trace_enabled()) return;
    const SchedulerTraceState current{ready_count, pending_count, running_count};
    if (previous == current) return;
    previous = current;
    trace::TraceEvent event;
    event.channel = trace::TraceChannel::kScheduler;
    event.importance = trace::TraceImportance::kTelemetry;
    event.name = "scheduler.ready_batch";
    event.attributes.emplace("ready_count", std::to_string(ready_count));
    event.attributes.emplace("pending_count", std::to_string(pending_count));
    event.attributes.emplace("running_count", std::to_string(running_count));
    (void)ctx.record_trace_event(std::move(event));
}
}  // namespace

ExecutionResult DAGExecutor::execute(const SimpleExecutionPlan& plan, RunContext& ctx) {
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
        callbacks[pnode.id] = pnode.execute;
        node_names[pnode.id] = pnode.name.empty() ? ("#" + std::to_string(pnode.id)) : pnode.name;
    }

    // --- 2. 执行状态 ---
    std::atomic<int> running{0};
    std::atomic<std::size_t> succeeded{0};
    std::atomic<std::size_t> failed{0};
    std::atomic<std::size_t> cancelled{0};
    std::atomic<std::size_t> paused{0};
    std::atomic<std::size_t> skipped{0};  // 缓存命中
    std::atomic<std::size_t> skipped_resume{0};

    // 辅助：发出事件
    auto emit = [&](ExecutionEvent::Type type, TaskId id, std::string msg = "") {
        ExecutionEvent ev;
        ev.type = type;
        ev.task_id = id;
        ev.run_id = ctx.run_id();
        ev.node_name = node_names.count(id) ? node_names[id] : "";
        ev.node_id = ev.node_name;
        ev.message = std::move(msg);
        ev.timestamp = std::chrono::system_clock::now();
        ctx.emit_event(ev);
    };

    auto mark_paused_boundary = [&]() {
        if (!ctx.pause_requested()) return false;
        if (paused.load(std::memory_order_acquire) == 0) {
            const auto pending = scheduler.pending_count();
            paused.store(pending == 0 ? 1 : pending, std::memory_order_release);
            ctx.mark_paused(pause_checkpoint_id(ctx, plan.workflow_name));
            emit(ExecutionEvent::Type::kRunPaused, 0, ctx.pause_reason());
        }
        return true;
    };

    // --- 3. 提交就绪任务 ---
    auto submit_ready = [&](TaskId id) {
        const auto node_id = node_names.count(id) ? node_names[id] : std::to_string(id);
        if (ctx.should_skip_resume_completed_node(node_id)) {
            skipped_resume.fetch_add(1, std::memory_order_relaxed);
            const auto checkpoint = ctx.resume_checkpoint();
            emit(ExecutionEvent::Type::kTaskSkippedByResume, id,
                 checkpoint.has_value() ? checkpoint->checkpoint_id : std::string{});
            scheduler.mark_completed(id, true);
            return;
        }
        if (ctx.cancellation_token().is_cancelled()) {
            scheduler.mark_cancelled(id);
            return;
        }

        // 缓存检查（M10：缓存命中 → SkippedByCache）
        if (cache) {
            // 使用节点名 + 空 fingerprint 做查找（M10 完整实现需要从 ExecutionPlan 传入
            // fingerprint） MVP: cache 可用但 fingerprint 暂未从 plan 传入 → 跳过缓存 M10
            // 完成后：CacheKey ck{fingerprint, node_name, version}; if (cache->exists(ck)) → skip
            // 当前阶段：保留接口，skipped_by_cache 计数为零（直到 M10 传入 fingerprint）
            (void)cache;
        }

        emit(ExecutionEvent::Type::kTaskStarted, id);
        running.fetch_add(1, std::memory_order_release);
        const bool submitted = [&] {
            try {
                return pool->submit_detached(concurrency::TaskPriority::kNormal, [&, id]() {
                    bool settled = false;
                    resource::ScopeGuard completion([&]() noexcept {
                        if (!settled) {
                            failed.fetch_add(1, std::memory_order_relaxed);
                            ctx.request_cancel();
                            try {
                                emit(ExecutionEvent::Type::kTaskFailed, id,
                                     "infrastructure exception during activation finalization");
                                scheduler.mark_completed(id, false);
                            } catch (
                                ...) { /* Cancellation and failure count remain authoritative. */
                            }
                        }
                        running.fetch_sub(1, std::memory_order_release);
                    });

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
                            auto status = Status::Error(ErrorCode::kTaskFailed, error_msg,
                                                        "runtime", std::to_string(id), "", "", "");
                            auto diag = diagnostics::Diagnostic::from_status(status, ctx.run_id(),
                                                                             std::to_string(id));
                            ctx.diagnostic_sink().emit(std::move(diag));
                        } catch (...) {
                            // The TaskFailed event above retains the original error;
                            // stop further work if its detailed diagnostic cannot be recorded.
                            ctx.request_cancel();
                        }
                    }

                    scheduler.mark_completed(id, ok);
                    settled = true;
                });
            } catch (...) {
                return false;
            }
        }();
        if (!submitted) {
            failed.fetch_add(1, std::memory_order_relaxed);
            running.fetch_sub(1, std::memory_order_release);
            emit(ExecutionEvent::Type::kTaskFailed, id, "线程池拒绝");
            scheduler.mark_completed(id, false);
        }
    };

    // --- 4. 启动初始就绪任务 ---
    resource::ScopeGuard join_owned_workers([&]() noexcept {
        if (running.load(std::memory_order_acquire) == 0) return;
        ctx.request_cancel();
        while (running.load(std::memory_order_acquire) > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    emit(ExecutionEvent::Type::kRunStarted, 0, plan.workflow_name);
    std::optional<SchedulerTraceState> scheduler_trace_state;
    if (!mark_paused_boundary()) {
        auto initial = scheduler.take_ready_tasks();
        record_scheduler_batch_trace(ctx, initial.size(), scheduler.pending_count(),
                                     running.load(std::memory_order_acquire),
                                     scheduler_trace_state);
        for (auto id : initial) {
            if (ctx.pause_requested()) break;
            submit_ready(id);
        }
    }

    // --- 5. 主调度循环 ---
    while (running.load(std::memory_order_acquire) > 0 || !scheduler.all_done()) {
        if (ctx.cancellation_token().is_cancelled() &&
            running.load(std::memory_order_acquire) == 0) {
            emit(ExecutionEvent::Type::kRunCancelled, 0);
            break;
        }
        if (running.load(std::memory_order_acquire) == 0 && mark_paused_boundary()) {
            break;
        }

        auto batch = scheduler.take_ready_tasks();
        record_scheduler_batch_trace(ctx, batch.size(), scheduler.pending_count(),
                                     running.load(std::memory_order_acquire),
                                     scheduler_trace_state);
        for (auto id : batch) {
            if (ctx.pause_requested()) break;
            submit_ready(id);
        }

        // 收集被取消/跳过任务
        auto cancel_batch = scheduler.take_cancelled_tasks();
        for (auto id : cancel_batch) {
            emit(ExecutionEvent::Type::kTaskCancelled, id);
        }
        cancelled.fetch_add(static_cast<std::size_t>(cancel_batch.size()),
                            std::memory_order_relaxed);

        if (batch.empty() && cancel_batch.empty() && running.load(std::memory_order_acquire) > 0) {
            scheduler.wait_for_work(10);
        }
    }

    // 最后一轮清理
    auto final_cancel = scheduler.take_cancelled_tasks();
    for (auto id : final_cancel) {
        emit(ExecutionEvent::Type::kTaskCancelled, id);
    }
    cancelled.fetch_add(static_cast<std::size_t>(final_cancel.size()), std::memory_order_relaxed);

    // --- 6. 汇总结果 ---
    mark_paused_boundary();

    result.succeeded = succeeded.load();
    result.failed = failed.load();
    result.cancelled = cancelled.load();
    result.paused = paused.load();
    result.skipped_by_cache = skipped.load();
    result.skipped_by_resume = skipped_resume.load();
    result.all_succeeded = (result.failed == 0 && result.cancelled == 0 && result.paused == 0 &&
                            result.succeeded + result.skipped_by_cache + result.skipped_by_resume ==
                                result.total_tasks);

    if (result.paused == 0) {
        emit(ExecutionEvent::Type::kRunCompleted, 0);
    }
    ctx.logger().info("DAG 执行完成: " + plan.workflow_name +
                      " (成功:" + std::to_string(result.succeeded) +
                      " 跳过:" + std::to_string(result.skipped_by_cache) +
                      " 失败:" + std::to_string(result.failed) +
                      " 取消:" + std::to_string(result.cancelled) + ")");

    return result;
}

ExecutionResult DAGExecutor::execute(const compiler::ExecutionPlan& plan, RunContext& ctx) {
    RuntimeSnapshotSession snapshot_session(ctx, plan);
    auto reject = [&](std::string code, std::string message, std::string node_id = {},
                      std::string pin_id = {}, std::string field_path = {},
                      std::string suggestion = {}) {
        auto result =
            reject_plan(ctx, plan, std::move(code), std::move(message), std::move(node_id),
                        std::move(pin_id), std::move(field_path), std::move(suggestion));
        snapshot_session.write(result);
        return result;
    };

    if (plan.nodes.empty()) {
        return reject("OO-RUNTIME-PLAN-001", "ExecutionPlan has no nodes", {}, {}, "nodes",
                      "Compile a non-empty graph before runtime execution.");
    }
    if (plan.topological_order.empty()) {
        return reject("OO-RUNTIME-PLAN-002", "ExecutionPlan missing topological_order", {}, {},
                      "topological_order", "Run GraphCompiler and preserve topological_order.");
    }

    std::unordered_map<std::string, const compiler::PlanNode*> nodes;
    nodes.reserve(plan.nodes.size());
    for (const auto& node : plan.nodes) {
        if (node.node_id.empty()) {
            return reject("OO-RUNTIME-PLAN-003", "ExecutionPlan node has empty node_id", {}, {},
                          "nodes[].node_id", "Every PlanNode must keep its graph node_id.");
        }
        auto inserted = nodes.emplace(node.node_id, &node);
        if (!inserted.second) {
            return reject("OO-RUNTIME-PLAN-004", "ExecutionPlan has duplicate node_id",
                          node.node_id, {}, "nodes[].node_id",
                          "Ensure GraphCompiler emits unique node ids.");
        }
    }

    std::unordered_set<std::string> topo_seen;
    std::unordered_map<std::string, std::size_t> topo_index;
    topo_seen.reserve(plan.topological_order.size());
    topo_index.reserve(plan.topological_order.size());
    for (std::size_t index = 0; index < plan.topological_order.size(); ++index) {
        const auto& node_id = plan.topological_order[index];
        if (nodes.find(node_id) == nodes.end()) {
            return reject("OO-RUNTIME-PLAN-005", "topological_order references missing node",
                          node_id, {}, "topological_order",
                          "Regenerate the ExecutionPlan from GraphCompiler.");
        }
        const auto inserted = topo_seen.insert(node_id);
        if (!inserted.second) {
            return reject("OO-RUNTIME-PLAN-010", "topological_order contains duplicate node",
                          node_id, {}, "topological_order",
                          "Ensure every PlanNode appears exactly once in topological_order.");
        }
        topo_index.emplace(node_id, index);
    }
    if (topo_seen.size() != nodes.size()) {
        return reject("OO-RUNTIME-PLAN-006", "topological_order does not cover every node", {}, {},
                      "topological_order",
                      "Ensure every PlanNode appears exactly once in topological_order.");
    }

    ctx.clear_data_input_bindings();
    ctx.clear_node_provenance_attributes();
    std::unordered_map<std::string, std::vector<std::string>> dependencies;
    std::unordered_map<std::string, std::vector<DataInputBinding>> data_bindings;
    IncomingEdgeMap incoming_edges;
    for (const auto& edge : plan.edges) {
        const auto from_it = nodes.find(edge.from_node_id);
        const auto to_it = nodes.find(edge.to_node_id);
        if (from_it == nodes.end() || to_it == nodes.end()) {
            return reject("OO-RUNTIME-PLAN-007", "ExecutionPlan edge references missing node",
                          to_it == nodes.end() ? edge.to_node_id : edge.from_node_id, {},
                          "edges[].node_id", "Regenerate the ExecutionPlan from GraphCompiler.");
        }
        if (!has_pin(*from_it->second, edge.from_pin_id)) {
            return reject("OO-RUNTIME-PLAN-008", "ExecutionPlan edge references missing source pin",
                          edge.from_node_id, edge.from_pin_id, "edges[].from_pin_id",
                          "Regenerate the ExecutionPlan from GraphCompiler.");
        }
        if (!has_pin(*to_it->second, edge.to_pin_id)) {
            return reject("OO-RUNTIME-PLAN-009", "ExecutionPlan edge references missing target pin",
                          edge.to_node_id, edge.to_pin_id, "edges[].to_pin_id",
                          "Regenerate the ExecutionPlan from GraphCompiler.");
        }
        if (edge.kind == blueprint::EdgeKind::kData) {
            const auto from_order = topo_index.at(edge.from_node_id);
            const auto to_order = topo_index.at(edge.to_node_id);
            if (from_order >= to_order) {
                return reject("OO-RUNTIME-PLAN-011",
                              "ExecutionPlan data edge violates topological_order", edge.to_node_id,
                              edge.to_pin_id, "topological_order",
                              "Regenerate the ExecutionPlan so every data edge source appears "
                              "before its target.");
            }
            dependencies[edge.to_node_id].push_back(edge.from_node_id);
            DataInputBinding binding;
            binding.target_pin_id = edge.to_pin_id;
            binding.source_node_id = edge.from_node_id;
            binding.source_pin_id = edge.from_pin_id;
            binding.schema_id =
                edge.connection.resolution != compiler::PlanConnectionResolution::kUnknown &&
                        !edge.connection.upstream_schema_id.empty()
                    ? edge.connection.upstream_schema_id
                    : edge.schema_id;
            binding.source_type_id = edge.from_type_id;
            binding.target_type_id = edge.to_type_id;
            data_bindings[edge.to_node_id].push_back(std::move(binding));
            incoming_edges[edge.to_node_id].push_back(&edge);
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
    std::atomic<std::size_t> paused{0};
    std::atomic<std::size_t> skipped{0};
    std::atomic<std::size_t> skipped_resume{0};
    std::atomic<bool> recovered{false};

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

    auto mark_paused_boundary = [&]() {
        if (!ctx.pause_requested()) return false;
        if (paused.load(std::memory_order_acquire) == 0) {
            const auto pending = scheduler.pending_count();
            paused.store(pending == 0 ? 1 : pending, std::memory_order_release);
            ctx.mark_paused(pause_checkpoint_id(ctx, plan.id));
            emit(ExecutionEvent::Type::kRunPaused, 0, ctx.pause_reason());
        }
        return true;
    };

    auto debug_boundary = [&](const compiler::PlanNode& node, debug::DebugBoundaryKind kind,
                              bool cache_hit = false) {
        auto controller = ctx.debug_controller();
        if (!controller) return Status::Ok();
        debug::DebugBoundary boundary;
        boundary.kind = kind;
        boundary.asset_id = plan.language.root_asset_id;
        boundary.node_id = node.node_id;
        boundary.cache_hit = cache_hit;
        auto captured = debug::capture_node_watches(node, kind, ctx, *controller);
        if (!captured.ok()) return captured;
        auto status = controller->on_boundary(boundary);
        const auto debug_status = controller->status();
        trace::TraceEvent event;
        event.channel = trace::TraceChannel::kDebug;
        event.importance = trace::TraceImportance::kAuditCritical;
        event.name = "debug.boundary";
        event.node_id = node.node_id;
        event.attributes.emplace("boundary", std::string(debug::to_string(kind)));
        event.attributes.emplace("debug_session_id", debug_status.debug_session_id);
        event.attributes.emplace("breakpoint_id", debug_status.breakpoint_id);
        event.attributes.emplace("cache_hit", cache_hit ? "true" : "false");
        (void)ctx.record_trace_event(std::move(event));
        ctx.set_node_provenance_attribute(node.node_id, "debug.session_id",
                                          debug_status.debug_session_id);
        ctx.set_node_provenance_attribute(node.node_id, "debug.last_boundary",
                                          std::string(debug::to_string(kind)));
        ctx.set_node_provenance_attribute(node.node_id, "debug.breakpoint_hits",
                                          std::to_string(debug_status.breakpoint_hit_count));
        if (cache_hit)
            ctx.set_node_provenance_attribute(node.node_id, "debug.cache_hit_not_entered", "true");
        return status;
    };

    auto submit_ready = [&](TaskId id) {
        const auto* node = task_nodes.at(id);
        const bool skip_by_resume = ctx.should_skip_resume_completed_node(node->node_id);
        if (ctx.cancellation_token().is_cancelled()) {
            scheduler.mark_cancelled(id);
            return;
        }

        auto materialized = materialize_m13_inputs_for_node(
            *node, incoming_edges, ctx, contract_adapter_executor_registry_,
            AdapterMaterializationMode::kSkipAdapters);
        if (!materialized.ok()) {
            failed.fetch_add(1, std::memory_order_relaxed);
            emit(ExecutionEvent::Type::kTaskFailed, id, materialized.message());
            emit_runtime_contract_diagnostic(ctx, *node, materialized);
            scheduler.mark_completed(id, false);
            return;
        }
        const auto before_debug = debug_boundary(*node, debug::DebugBoundaryKind::kBeforeNode);
        if (!before_debug.ok()) {
            scheduler.mark_cancelled(id);
            return;
        }

        std::optional<cache::CacheKey> runtime_cache_key = ctx.cache_key_for_node(node->node_id);
        auto* runtime_cache_store = ctx.cache_store();
        if (runtime_cache_store != nullptr && !runtime_cache_key.has_value()) {
            auto built_key = build_runtime_node_cache_key(plan, *node, ctx);
            if (built_key.ok()) {
                runtime_cache_key = std::move(built_key).value();
                ctx.set_cache_key(node->node_id, *runtime_cache_key);
            } else {
                auto status = built_key.status();
                emit_runtime_warning(
                    ctx, "OO-RUNTIME-CACHE-KEY-001", status.message(), node->node_id,
                    status.pin_id(), status.field_path(),
                    "Runtime will execute the node without using cache for this task.");
            }
        }
        if (skip_by_resume) {
            if (runtime_cache_store == nullptr) {
                failed.fetch_add(1, std::memory_order_relaxed);
                emit(ExecutionEvent::Type::kTaskFailed, id,
                     "resume checkpoint requires cache store");
                emit_runtime_diagnostic(
                    ctx, "OO-RUNTIME-RESUME-001",
                    "Resume completed node cannot be restored without a runtime cache store",
                    node->node_id, {}, "resume.checkpoint",
                    "Provide the same cache_root used by the paused run or run without resume.");
                scheduler.mark_completed(id, false);
                return;
            }
            if (!runtime_cache_key.has_value()) {
                failed.fetch_add(1, std::memory_order_relaxed);
                emit(ExecutionEvent::Type::kTaskFailed, id,
                     "resume checkpoint cache key unavailable");
                emit_runtime_diagnostic(
                    ctx, "OO-RUNTIME-RESUME-002",
                    "Resume completed node cache key could not be built", node->node_id, {},
                    "resume.checkpoint",
                    "Restore upstream completed nodes first or discard the checkpoint.");
                scheduler.mark_completed(id, false);
                return;
            }
            auto cached = detail::read_runtime_cache(*runtime_cache_store, *runtime_cache_key);
            if (cached.ok()) {
                const auto before_cache = ctx.checkpoint_node_data({node->node_id});
                auto restored = restore_runtime_node_cache_entry(*node, cached.value(), ctx);
                if (restored.ok()) restored = validate_domain_node_values(*node, ctx, true);
                if (restored.ok()) {
                    skipped_resume.fetch_add(1, std::memory_order_relaxed);
                    const auto checkpoint = ctx.resume_checkpoint();
                    emit(ExecutionEvent::Type::kTaskSkippedByResume, id,
                         checkpoint.has_value() ? checkpoint->checkpoint_id : std::string{});
                    scheduler.mark_completed(id, true);
                    return;
                }
                const auto rollback_cache =
                    ctx.restore_node_checkpoint_data({node->node_id}, before_cache);
                if (!rollback_cache.ok()) {
                    failed.fetch_add(1, std::memory_order_relaxed);
                    emit_runtime_contract_diagnostic(ctx, *node, rollback_cache);
                    scheduler.mark_completed(id, false);
                    return;
                }
                failed.fetch_add(1, std::memory_order_relaxed);
                emit(ExecutionEvent::Type::kTaskFailed, id, restored.message());
                emit_runtime_warning(ctx, "OO-RUNTIME-RESUME-003", restored.message(),
                                     node->node_id, restored.pin_id(), restored.field_path(),
                                     "Resume requires a valid runtime cache entry for every "
                                     "skipped completed node.");
                scheduler.mark_completed(id, false);
                return;
            }
            auto status = cached.status();
            failed.fetch_add(1, std::memory_order_relaxed);
            emit(ExecutionEvent::Type::kTaskFailed, id, status.message());
            emit_runtime_warning(ctx, "OO-RUNTIME-RESUME-004", status.message(), node->node_id,
                                 status.pin_id(), status.field_path(),
                                 "Resume requires a cache hit for every skipped completed node.");
            scheduler.mark_completed(id, false);
            return;
        }
        if (runtime_cache_key.has_value() && runtime_cache_store != nullptr) {
            auto cached = detail::read_runtime_cache(*runtime_cache_store, *runtime_cache_key);
            if (cached.ok()) {
                const auto before_cache = ctx.checkpoint_node_data({node->node_id});
                auto restored = restore_runtime_node_cache_entry(*node, cached.value(), ctx);
                if (restored.ok()) restored = validate_domain_node_values(*node, ctx, true);
                if (restored.ok()) {
                    skipped.fetch_add(1, std::memory_order_relaxed);
                    emit(ExecutionEvent::Type::kTaskSkippedByCache, id,
                         runtime_cache_key->to_string());
                    (void)debug_boundary(*node, debug::DebugBoundaryKind::kAfterNode, true);
                    scheduler.mark_completed(id, true);
                    return;
                }
                const auto rollback_cache =
                    ctx.restore_node_checkpoint_data({node->node_id}, before_cache);
                if (!rollback_cache.ok()) {
                    failed.fetch_add(1, std::memory_order_relaxed);
                    emit_runtime_contract_diagnostic(ctx, *node, rollback_cache);
                    scheduler.mark_completed(id, false);
                    return;
                }
                emit_runtime_warning(ctx, "OO-RUNTIME-CACHE-RESTORE-001", restored.message(),
                                     node->node_id, restored.pin_id(), restored.field_path(),
                                     "Runtime will recompute the node and overwrite the invalid "
                                     "cache entry if execution succeeds.");
            } else {
                auto status = cached.status();
                if (status.code() != ErrorCode::kFileNotFound) {
                    emit_runtime_warning(
                        ctx, "OO-RUNTIME-CACHE-READ-001", status.message(), node->node_id,
                        status.pin_id(), status.field_path(),
                        "Runtime will recompute the node because the cache entry is unavailable.");
                }
            }
        }

        if (ctx.is_cached_node(node->node_id)) {
            skipped.fetch_add(1, std::memory_order_relaxed);
            emit(ExecutionEvent::Type::kTaskSkippedByCache, id);
            (void)debug_boundary(*node, debug::DebugBoundaryKind::kAfterNode, true);
            scheduler.mark_completed(id, true);
            return;
        }

        if (node->control.kind != blueprint::ControlNodeKind::kNone &&
            node->control.kind != blueprint::ControlNodeKind::kUnknown) {
            failed.fetch_add(1, std::memory_order_relaxed);
            emit(ExecutionEvent::Type::kTaskFailed, id,
                 "Framework control nodes require hybrid-token execution");
            emit_runtime_diagnostic(
                ctx, "OO-RUNTIME-HYBRID-REQUIRED-001",
                "Framework control nodes cannot execute through the dataflow DAG runtime",
                node->node_id, {}, "nodes." + node->node_id + ".control.kind",
                "Compile the BlueprintDocument with execution_model=hybrid_token and execute "
                "ExecutionPlan v4.");
            scheduler.mark_completed(id, false);
            return;
        }
        const bool language_call_node =
            node->language.kind == blueprint::LanguageNodeKind::kCall ||
            node->language.kind == blueprint::LanguageNodeKind::kInterfaceCall;
        const NodeExecutor* node_executor = nullptr;
        if (!language_call_node && node_executor_registry_ != nullptr) {
            node_executor = node_executor_registry_->find_executor(*node);
        }
        if (language_call_node && blueprint_language_runtime_ == nullptr) {
            failed.fetch_add(1, std::memory_order_relaxed);
            emit(ExecutionEvent::Type::kTaskFailed, id, "missing Blueprint language runtime");
            scheduler.mark_completed(id, false);
            return;
        }
        if (!language_call_node && node_executor == nullptr) {
            failed.fetch_add(1, std::memory_order_relaxed);
            emit(ExecutionEvent::Type::kTaskFailed, id, "missing node executor");
            emit_runtime_diagnostic(
                ctx, "OO-RUNTIME-EXECUTOR-001", "No executor registered for manifest node",
                node->node_id, {}, "nodes." + node->node_id + ".manifest_node_id",
                "Register a runtime executor for " + node->manifest_node_id + ".");
            scheduler.mark_completed(id, false);
            return;
        }

        emit(ExecutionEvent::Type::kTaskStarted, id);
        const auto cache_key_for_write = runtime_cache_key;
        auto* cache_store_for_write = runtime_cache_store;
        const auto* adapter_registry_for_node = contract_adapter_executor_registry_;
        auto* language_runtime_for_node = blueprint_language_runtime_;
        const auto kind = language_call_node
                              ? concurrency::TaskKind::kIoBound
                              : (node_executor_registry_ ? node_executor_registry_->task_kind(*node)
                                                         : concurrency::TaskKind::kCpuBound);
        const auto submit = kind == concurrency::TaskKind::kIoBound
                                ? &concurrency::ThreadPool::submit_io_detached
                                : &concurrency::ThreadPool::submit_detached;
        running.fetch_add(1, std::memory_order_release);
        const bool submitted = [&] {
            try {
                return (pool->*submit)(
                    concurrency::TaskPriority::kNormal,
                    [&, id, node, node_executor, cache_key_for_write, cache_store_for_write,
                     adapter_registry_for_node, language_call_node, language_runtime_for_node]() {
                        bool settled = false;
                        resource::ScopeGuard completion([&]() noexcept {
                            if (!settled) {
                                failed.fetch_add(1, std::memory_order_relaxed);
                                ctx.request_cancel();
                                try {
                                    std::vector<Endpoint> unpublished;
                                    for (const auto& pin : node->outputs)
                                        if (pin.kind == blueprint::PinKind::kData)
                                            unpublished.push_back({contracts::NodeId(node->node_id),
                                                                   contracts::PinId(pin.pin_id)});
                                    ctx.erase_endpoint_data(unpublished);
                                    emit(ExecutionEvent::Type::kTaskFailed, id,
                                         "infrastructure exception during activation finalization");
                                    scheduler.mark_completed(id, false);
                                } catch (...) { /* Cancellation and failure count remain
                                                   authoritative. */
                                }
                            }
                            running.fetch_sub(1, std::memory_order_release);
                        });

                        bool ok = false;
                        bool cancelled_status = false;
                        bool call_paused = false;
                        bool call_recovered = false;
                        LanguageSourceLocation call_error_location;
                        std::string error_msg;
                        std::optional<Status> contract_error;
                        try {
                            auto adapter_status = materialize_m13_inputs_for_node(
                                *node, incoming_edges, ctx, adapter_registry_for_node,
                                AdapterMaterializationMode::kExecuteAdapters);
                            if (!adapter_status.ok()) {
                                contract_error = adapter_status;
                                error_msg = adapter_status.message();
                            } else if (language_call_node) {
                                std::map<std::string, RunContext::DataPayload> inputs;
                                for (const auto& pin : node->inputs) {
                                    if (pin.kind == blueprint::PinKind::kData &&
                                        ctx.has_data(node->node_id, pin.pin_id, pin.schema_id,
                                                     pin.type_id)) {
                                        inputs[pin.pin_id] = ctx.get_data(
                                            node->node_id, pin.pin_id, pin.schema_id, pin.type_id);
                                    }
                                }
                                auto invocation_runtime =
                                    language_runtime_for_node->make_invocation_runtime();
                                const auto checkpoint = ctx.resume_checkpoint();
                                const auto saved_call =
                                    checkpoint
                                        ? checkpoint->language_checkpoints.find(node->node_id)
                                        : std::map<std::string, std::string>::const_iterator{};
                                auto invoked =
                                    checkpoint &&
                                            saved_call != checkpoint->language_checkpoints.end()
                                        ? invocation_runtime->resume(saved_call->second, ctx,
                                                                     &call_error_location)
                                        : invocation_runtime->invoke(
                                              node->language.target_asset_id,
                                              plan.language.root_asset_id + "/" + node->node_id,
                                              std::move(inputs), ctx, &call_error_location);
                                ok = invoked.ok();
                                if (!ok) {
                                    contract_error = invoked.status();
                                    error_msg = invoked.status().message();
                                    cancelled_status =
                                        invoked.status().code() == ErrorCode::kCancelled;
                                } else if (invoked.value().paused) {
                                    call_paused = true;
                                    ok = false;
                                    ctx.set_language_checkpoint(node->node_id,
                                                                invoked.value().checkpoint_json);
                                    ctx.request_pause("nested call paused");
                                } else {
                                    call_recovered = invoked.value().completed_with_recovery;
                                    if (call_recovered)
                                        recovered.store(true, std::memory_order_release);
                                    const auto attributes =
                                        ctx.node_provenance_attributes(node->node_id);
                                    ctx.set_node_provenance_attribute(
                                        node->node_id,
                                        attributes.contains("language.frame_id")
                                            ? "language.child_frame_id"
                                            : "language.frame_id",
                                        invoked.value().frame_id);
                                    ctx.set_node_provenance_attribute(node->node_id,
                                                                      "language.state_digest",
                                                                      invoked.value().state_digest);
                                    for (const auto& pin : node->outputs) {
                                        const auto value = invoked.value().outputs.find(pin.pin_id);
                                        if (value != invoked.value().outputs.end()) {
                                            ctx.put_data(node->node_id, pin.pin_id, pin.schema_id,
                                                         pin.type_id, value->second);
                                        }
                                    }
                                }
                            } else {
                                (*node_executor)(*node, ctx);
                                ok = true;
                            }
                            if (ok) {
                                const auto validated =
                                    validate_domain_node_values(*node, ctx, true);
                                if (!validated.ok()) {
                                    ok = false;
                                    contract_error = validated;
                                    error_msg = validated.message();
                                }
                            }
                        } catch (const std::exception& e) {
                            error_msg = e.what();
                        } catch (...) {
                            error_msg = "unknown exception";
                        }

                        if (!call_paused && ctx.cancellation_token().is_cancelled()) {
                            ok = false;
                            cancelled_status = true;
                            if (error_msg.empty())
                                error_msg = "node activation cancelled before result commit";
                        }
                        if (!ok && !call_paused) {
                            std::vector<Endpoint> unpublished;
                            for (const auto& pin : node->outputs)
                                if (pin.kind == blueprint::PinKind::kData)
                                    unpublished.push_back({contracts::NodeId(node->node_id),
                                                           contracts::PinId(pin.pin_id)});
                            ctx.erase_endpoint_data(unpublished);
                        }

                        if (call_paused) {
                            // Leave this scheduler task pending: its continuation owns all
                            // unpublished outputs.
                            settled = true;
                            return;
                        }
                        if (ok) {
                            if (!call_recovered && cache_store_for_write != nullptr &&
                                cache_key_for_write.has_value() && !node->outputs.empty()) {
                                auto entry = build_runtime_node_cache_entry(*node, ctx);
                                if (entry.ok()) {
                                    auto status = detail::write_runtime_cache(
                                        *cache_store_for_write, *cache_key_for_write,
                                        entry.value());
                                    if (!status.ok()) {
                                        emit_runtime_warning(
                                            ctx, "OO-RUNTIME-CACHE-WRITE-001", status.message(),
                                            node->node_id, status.pin_id(), status.field_path(),
                                            "Execution result remains valid, but this node will "
                                            "not be "
                                            "reusable from cache until the write succeeds.");
                                    }
                                } else {
                                    auto status = entry.status();
                                    emit_runtime_warning(
                                        ctx, "OO-RUNTIME-CACHE-PACK-001", status.message(),
                                        node->node_id, status.pin_id(), status.field_path(),
                                        "Execution result remains valid, but Runtime will "
                                        "not cache incomplete node outputs.");
                                }
                            }
                            succeeded.fetch_add(1, std::memory_order_relaxed);
                            emit(ExecutionEvent::Type::kTaskCompleted, id);
                        } else if (cancelled_status) {
                            ctx.request_cancel();
                            cancelled.fetch_add(1, std::memory_order_relaxed);
                            emit(ExecutionEvent::Type::kTaskCancelled, id, error_msg);
                        } else {
                            failed.fetch_add(1, std::memory_order_relaxed);
                            emit(ExecutionEvent::Type::kTaskFailed, id, error_msg);
                            if (contract_error.has_value() &&
                                !call_error_location.asset_id.empty()) {
                                auto diagnostic = diagnostics::Diagnostic::from_status(
                                    *contract_error, ctx.run_id());
                                diagnostic.asset_id = call_error_location.asset_id;
                                diagnostic.call_site_path = call_error_location.call_site_path;
                                diagnostic.node_id = call_error_location.node_id;
                                diagnostic.pin_id = call_error_location.pin_id;
                                ctx.diagnostic_sink().emit(std::move(diagnostic));
                            } else if (contract_error.has_value()) {
                                emit_runtime_contract_diagnostic(ctx, *node, *contract_error);
                            } else {
                                emit_runtime_diagnostic(
                                    ctx, "OO-RUNTIME-TASK-001",
                                    error_msg.empty() ? "node executor failed" : error_msg,
                                    node->node_id, {}, "nodes." + node->node_id,
                                    "Inspect the node executor and its canonical inputs.");
                            }
                        }

                        const auto after_debug =
                            debug_boundary(*node, debug::DebugBoundaryKind::kAfterNode);
                        if (!after_debug.ok()) ctx.request_cancel();
                        scheduler.mark_completed(id, ok);
                        settled = true;
                    });
            } catch (...) {
                return false;
            }
        }();
        if (!submitted) {
            failed.fetch_add(1, std::memory_order_relaxed);
            running.fetch_sub(1, std::memory_order_release);
            emit(ExecutionEvent::Type::kTaskFailed, id, "thread pool rejected task");
            scheduler.mark_completed(id, false);
        }
    };

    resource::ScopeGuard join_owned_workers([&]() noexcept {
        if (running.load(std::memory_order_acquire) == 0) return;
        ctx.request_cancel();
        while (running.load(std::memory_order_acquire) > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    emit(ExecutionEvent::Type::kRunStarted, 0, plan.id);
    std::optional<SchedulerTraceState> scheduler_trace_state;
    if (!mark_paused_boundary()) {
        auto initial = scheduler.take_ready_tasks();
        record_scheduler_batch_trace(ctx, initial.size(), scheduler.pending_count(),
                                     running.load(std::memory_order_acquire),
                                     scheduler_trace_state);
        for (auto id : initial) {
            if (ctx.pause_requested()) break;
            submit_ready(id);
        }
    }

    while (running.load(std::memory_order_acquire) > 0 || !scheduler.all_done()) {
        if (ctx.cancellation_token().is_cancelled() &&
            running.load(std::memory_order_acquire) == 0) {
            emit(ExecutionEvent::Type::kRunCancelled, 0);
            break;
        }
        if (running.load(std::memory_order_acquire) == 0 && mark_paused_boundary()) {
            break;
        }

        auto batch = scheduler.take_ready_tasks();
        record_scheduler_batch_trace(ctx, batch.size(), scheduler.pending_count(),
                                     running.load(std::memory_order_acquire),
                                     scheduler_trace_state);
        for (auto id : batch) {
            if (ctx.pause_requested()) break;
            submit_ready(id);
        }

        auto cancel_batch = scheduler.take_cancelled_tasks();
        for (auto id : cancel_batch) {
            emit(ExecutionEvent::Type::kTaskCancelled, id);
        }
        cancelled.fetch_add(cancel_batch.size(), std::memory_order_relaxed);

        if (batch.empty() && cancel_batch.empty() && running.load(std::memory_order_acquire) > 0) {
            scheduler.wait_for_work(10);
        } else if (batch.empty() && cancel_batch.empty() &&
                   scheduler.is_stranded(
                       static_cast<std::size_t>(running.load(std::memory_order_acquire)))) {
            const auto stranded = scheduler.pending_count();
            failed.fetch_add(stranded == 0 ? 1 : stranded, std::memory_order_relaxed);
            emit_runtime_diagnostic(
                ctx, "OO-RUNTIME-SCHEDULER-001",
                "Scheduler has pending tasks but no ready or running work", {}, {},
                "topological_order",
                "Validate ExecutionPlan dependencies before runtime execution.");
            break;
        }
    }

    auto final_cancel = scheduler.take_cancelled_tasks();
    for (auto id : final_cancel) {
        emit(ExecutionEvent::Type::kTaskCancelled, id);
    }
    cancelled.fetch_add(final_cancel.size(), std::memory_order_relaxed);

    mark_paused_boundary();

    result.succeeded = succeeded.load();
    result.failed = failed.load();
    result.cancelled = cancelled.load();
    result.paused = paused.load();
    result.skipped_by_cache = skipped.load();
    result.skipped_by_resume = skipped_resume.load();
    result.completed_with_recovery = recovered.load(std::memory_order_acquire) &&
                                     result.failed == 0 && result.cancelled == 0 &&
                                     result.paused == 0;
    result.all_succeeded = (!result.completed_with_recovery && result.failed == 0 &&
                            result.cancelled == 0 && result.paused == 0 &&
                            result.succeeded + result.skipped_by_cache + result.skipped_by_resume ==
                                result.total_tasks);

    if (result.paused == 0) {
        emit(ExecutionEvent::Type::kRunCompleted, 0);
    }
    ctx.logger().info("ExecutionPlan 执行完成: " + plan.id);
    snapshot_session.write(result);
    return result;
}

}  // namespace openocean::runtime
