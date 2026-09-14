#pragma once
#include "openocean/concurrency/thread_pool_options.hpp"
#include "openocean/runtime/runtime_addresses.hpp"
/// @file dag_executor.hpp
/// @brief DAGExecutor — DAG 任务图执行器（Phase 4 基础设施集成）。
///
/// 依赖所有基础设施模块：ThreadPool, ObjectPool, ResourceManager,
/// CacheStore, DiagnosticSink, Logger, CancellationToken。
///
/// 设计原则（来自基础设施设计评审 §8 + §20）：
///   - Task 状态机：Pending → Ready → Running → Succeeded/Failed/Cancelled/SkippedByCache
///   - 失败传播：上游失败 → 下游递归取消（mark_cancelled）
///   - 缓存命中：SkippedByCache，仍记录 provenance
///   - 执行模型：仅执行 ExecutionPlan，不直接执行蓝图 Graph

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "execution_event.hpp"
#include "execution_result.hpp"
#include "openocean/base/status.hpp"
#include "openocean/compiler/execution_plan.hpp"
#include "task.hpp"

namespace openocean {
namespace runtime {

// 前向声明
class RunContext;
class BlueprintLanguageRuntime;

/// @brief 简化的执行计划（Phase 4 MVP）。
///
/// 完整实现（来自 M05 GraphCompiler 的 ExecutionPlan）在领域层。
/// 基础设施层仅需要节点列表 + 依赖关系即可验证调度器。
struct SimplePlanNode {
    TaskId id;
    std::string name;
    std::vector<TaskId> dependencies;  ///< 上游依赖的任务 ID 列表
    std::function<void()> execute;     ///< 执行回调（mock 或真实节点函数）
};

struct SimpleExecutionPlan {
    std::string workflow_name;
    std::vector<SimplePlanNode> nodes;
};

/// @brief DAG 执行结果摘要。

using NodeExecutor = std::function<void(const compiler::PlanNode&, RunContext&)>;
using ContractAdapterExecutor = std::function<Status(const compiler::PlanEdge&, RunContext&)>;

[[nodiscard]] ExecutorKey node_executor_key(const compiler::PlanNode& node);

class NodeExecutorRegistry {
public:
    [[nodiscard]] bool register_executor(
        ExecutorKey key, NodeExecutor executor,
        concurrency::TaskKind kind = concurrency::TaskKind::kCpuBound);
    [[nodiscard]] const NodeExecutor* find_executor(const ExecutorKey& key) const noexcept;
    [[nodiscard]] bool register_executor(
        std::string manifest_node_id, NodeExecutor executor,
        concurrency::TaskKind kind = concurrency::TaskKind::kCpuBound);
    [[nodiscard]] concurrency::TaskKind task_kind(const compiler::PlanNode& node) const noexcept;
    [[nodiscard]] const NodeExecutor* find_executor(
        std::string_view manifest_node_id) const noexcept;
    [[nodiscard]] const NodeExecutor* find_executor(const compiler::PlanNode& node) const noexcept;
    void clear() noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return executors_.size(); }

private:
    std::unordered_map<ExecutorKey, NodeExecutor> executors_;
    std::unordered_map<ExecutorKey, concurrency::TaskKind> task_kinds_;
};

class ContractAdapterExecutorRegistry {
public:
    [[nodiscard]] bool register_executor(std::string adapter_id, ContractAdapterExecutor executor);
    [[nodiscard]] const ContractAdapterExecutor* find_executor(
        std::string_view adapter_id) const noexcept;
    void clear() noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return executors_.size(); }

private:
    std::unordered_map<std::string, ContractAdapterExecutor> executors_;
};

/// Materialize all data inputs for one plan node using the same direct,
/// declarative-mapping, and adapter semantics as DAGExecutor.
[[nodiscard]] Status materialize_plan_node_inputs(
    const compiler::ExecutionPlan& plan, const compiler::PlanNode& node, RunContext& context,
    const ContractAdapterExecutorRegistry* adapter_registry = nullptr);

// =============================================================================
// DAGExecutor — DAG 任务执行器
// =============================================================================

/// @brief 执行编译后的 DAG 任务图。
///
/// 基础设施层的 DAGExecutor 负责：
///   - 依赖解析（通过 Scheduler 依赖计数法）
///   - 并行调度（通过 ThreadPool）
///   - 失败传播（上游失败 → 下游递归取消，计入 result.cancelled）
///   - 缓存集成（检查 CacheStore，命中则跳过）
///   - 事件流（通过 ExecutionEvent）
///
/// 领域层 M06 可在此基础上扩展控制流、迭代等功能。
class DAGExecutor {
public:
    DAGExecutor() = default;

    void set_node_executor_registry(const NodeExecutorRegistry* registry) noexcept {
        node_executor_registry_ = registry;
    }

    void set_contract_adapter_executor_registry(
        const ContractAdapterExecutorRegistry* registry) noexcept {
        contract_adapter_executor_registry_ = registry;
    }

    void set_blueprint_language_runtime(BlueprintLanguageRuntime* runtime) noexcept {
        blueprint_language_runtime_ = runtime;
    }

    /// @brief 执行给定的执行计划（使用 Scheduler 进行完整依赖调度）。
    /// @param plan 执行计划（节点列表 + 依赖关系）。
    /// @param ctx 运行上下文（聚合所有基础设施对象）。
    /// @return 执行结果摘要（含成功/失败/取消/跳过的精确计数）。
    [[nodiscard]] ExecutionResult execute(const SimpleExecutionPlan& plan, RunContext& ctx);

    /// @brief 执行 M05 GraphCompiler 生成的正式 ExecutionPlan v0。
    [[nodiscard]] ExecutionResult execute(const compiler::ExecutionPlan& plan, RunContext& ctx);

private:
    const NodeExecutorRegistry* node_executor_registry_ = nullptr;
    const ContractAdapterExecutorRegistry* contract_adapter_executor_registry_ = nullptr;
    BlueprintLanguageRuntime* blueprint_language_runtime_ = nullptr;
};

}  // namespace runtime
}  // namespace openocean
