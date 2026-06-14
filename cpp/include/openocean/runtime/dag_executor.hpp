#pragma once
/// @file dag_executor.hpp
/// @brief DagExecutor — DAG 任务图执行器（Phase 4 基础设施集成）。
///
/// 依赖所有基础设施模块：ThreadPool, ObjectPool, ResourceManager,
/// CacheStore, DiagnosticSink, Logger, CancellationToken。
///
/// 设计原则（来自基础设施设计评审 §8 + §20）：
///   - Task 状态机：Pending → Ready → Running → Succeeded/Failed/Cancelled/SkippedByCache
///   - 失败传播：上游失败 → 下游标记为 skipped
///   - 缓存命中：SkippedByCache，仍记录 provenance
///   - 执行模型：仅执行 ExecutionPlan，不直接执行蓝图 Graph

#include "openocean/base/status.hpp"
#include "task.hpp"
#include "execution_event.hpp"

#include <functional>
#include <vector>

namespace openocean {
namespace runtime {

// 前向声明
class RunContext;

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
struct ExecutionResult {
    std::size_t total_tasks     = 0;
    std::size_t succeeded       = 0;
    std::size_t failed          = 0;
    std::size_t cancelled       = 0;
    std::size_t skipped_by_cache = 0;
    bool all_succeeded          = false;
};

// =============================================================================
// DagExecutor — DAG 任务执行器
// =============================================================================

/// @brief 执行编译后的 DAG 任务图。
///
/// 基础设施层的 DagExecutor 负责：
///   - 依赖解析（计数法：每个 Task 记录剩余依赖数，为 0 时提交执行）
///   - 并行调度（通过 ThreadPool）
///   - 失败传播（默认：上游失败 → 下游跳过）
///   - 缓存集成（检查 CacheStore，命中则跳过）
///   - 事件流（通过 ExecutionEvent）
///
/// 领域层 M06 可在此基础上扩展控制流、迭代等功能。
class DagExecutor {
public:
    DagExecutor() = default;

    /// @brief 执行给定的执行计划。
    /// @param plan 简化的执行计划。
    /// @param ctx 运行上下文（聚合所有基础设施对象）。
    /// @return 执行结果摘要。
    [[nodiscard]] ExecutionResult execute(
        const SimpleExecutionPlan& plan,
        RunContext& ctx);

private:
    /// @brief 统计未完成的依赖数，将无依赖的节点标记为 Ready。
    void prepare_tasks(const SimpleExecutionPlan& plan,
                       std::vector<Task*>& ready_queue,
                       RunContext& ctx);
};

}  // namespace runtime
}  // namespace openocean
