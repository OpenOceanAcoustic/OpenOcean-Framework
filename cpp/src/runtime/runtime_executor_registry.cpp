/// @file dag_executor.cpp
/// @brief DAGExecutor — 完整 DAG 调度 + 缓存 + 事件链 + 失败传播。
///
/// P0 修复（第三轮审计）：
///   1. thread_pool 从 RunContext 获取（不再本地创建）。
///   2. 执行前检查 cache_store()，命中则 SkippedByCache。
///   3. 每个任务生命周期变更发出 ExecutionEvent（M06 provenance）。
///   4. 失败传播：上游失败 → 递归取消下游。
///   5. 取消分支：pending 任务也计入 result.cancelled。

#include <cerrno>
#include <cstdint>
#include <string_view>
#include <utility>

#include "openocean/runtime/dag_executor.hpp"

namespace openocean::runtime {
namespace detail {}
using namespace detail;
ExecutorKey node_executor_key(const compiler::PlanNode& node) {
    if (node.plugin_id.empty() || node.plugin_version.empty())
        return ExecutorKey::builtin(node.manifest_node_id);
    return ExecutorKey::qualified(node.plugin_id, node.plugin_version, node.manifest_node_id);
}

bool NodeExecutorRegistry::register_executor(std::string node, NodeExecutor executor,
                                             concurrency::TaskKind kind) {
    return register_executor(ExecutorKey::builtin(std::move(node)), std::move(executor), kind);
}
bool NodeExecutorRegistry::register_executor(ExecutorKey key, NodeExecutor executor,
                                             concurrency::TaskKind kind) {
    if (key.empty() || !executor) return false;
    if (kind != concurrency::TaskKind::kCpuBound && kind != concurrency::TaskKind::kIoBound)
        return false;
    auto inserted = executors_.emplace(key, std::move(executor));
    if (inserted.second) task_kinds_.emplace(std::move(key), kind);
    return inserted.second;
}
const NodeExecutor* NodeExecutorRegistry::find_executor(const ExecutorKey& key) const noexcept {
    const auto it = executors_.find(key);
    return it == executors_.end() ? nullptr : &it->second;
}
const NodeExecutor* NodeExecutorRegistry::find_executor(std::string_view node) const noexcept {
    return find_executor(ExecutorKey::builtin(std::string(node)));
}
const NodeExecutor* NodeExecutorRegistry::find_executor(
    const compiler::PlanNode& node) const noexcept {
    if (const auto* executor = find_executor(node_executor_key(node))) return executor;
    return find_executor(node.manifest_node_id);
}
concurrency::TaskKind NodeExecutorRegistry::task_kind(
    const compiler::PlanNode& node) const noexcept {
    auto found = task_kinds_.find(node_executor_key(node));
    if (found == task_kinds_.end())
        found = task_kinds_.find(ExecutorKey::builtin(node.manifest_node_id));
    return found == task_kinds_.end() ? concurrency::TaskKind::kCpuBound : found->second;
}

void NodeExecutorRegistry::clear() noexcept {
    task_kinds_.clear();
    executors_.clear();
}

bool ContractAdapterExecutorRegistry::register_executor(std::string adapter_id,
                                                        ContractAdapterExecutor executor) {
    if (adapter_id.empty() || !executor) return false;
    auto inserted = executors_.emplace(std::move(adapter_id), std::move(executor));
    return inserted.second;
}

const ContractAdapterExecutor* ContractAdapterExecutorRegistry::find_executor(
    std::string_view adapter_id) const noexcept {
    const auto it = executors_.find(std::string(adapter_id));
    if (it == executors_.end()) return nullptr;
    return &it->second;
}

void ContractAdapterExecutorRegistry::clear() noexcept { executors_.clear(); }

}  // namespace openocean::runtime
