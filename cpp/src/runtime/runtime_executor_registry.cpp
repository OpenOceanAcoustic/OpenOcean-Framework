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
namespace {
bool valid_name(std::string_view name) noexcept {
    return !name.empty() && name.find('\0') == std::string_view::npos;
}
bool valid_plan_identity(const compiler::PlanNode& node) noexcept {
    return valid_name(node.manifest_node_id) &&
           (node.plugin_id.empty() || valid_name(node.plugin_id)) &&
           (node.plugin_version.empty() || valid_name(node.plugin_version));
}
}  // namespace
ExecutorKey node_executor_key(const compiler::PlanNode& node) {
    if (node.plugin_id.empty() || node.plugin_version.empty())
        return ExecutorKey::builtin(node.manifest_node_id);
    return ExecutorKey::qualified(node.plugin_id, node.plugin_version, node.manifest_node_id);
}

bool NodeExecutorRegistry::register_executor(std::string node, NodeExecutor executor,
                                             concurrency::TaskKind kind) {
    if (!valid_name(node)) return false;
    return register_executor(ExecutorKey::builtin(std::move(node)), std::move(executor), kind);
}
bool NodeExecutorRegistry::register_executor(ExecutorKey key, NodeExecutor executor,
                                             concurrency::TaskKind kind) {
    if (!key.valid() || !executor) return false;
    if (kind != concurrency::TaskKind::kCpuBound && kind != concurrency::TaskKind::kIoBound)
        return false;
    auto inserted = executors_.emplace(key, std::move(executor));
    if (inserted.second) {
        try {
            task_kinds_.emplace(std::move(key), kind);
        } catch (...) {
            executors_.erase(inserted.first);
            throw;
        }
    }
    return inserted.second;
}
const NodeExecutor* NodeExecutorRegistry::find_executor(const ExecutorKey& key) const noexcept {
    if (!key.valid()) return nullptr;
    const auto it = executors_.find(key);
    return it == executors_.end() ? nullptr : &it->second;
}
const NodeExecutor* NodeExecutorRegistry::find_executor(std::string_view node) const {
    if (!valid_name(node)) return nullptr;
    return find_executor(ExecutorKey::builtin(std::string(node)));
}
const NodeExecutor* NodeExecutorRegistry::find_executor(const compiler::PlanNode& node) const {
    if (!valid_plan_identity(node)) return nullptr;
    if (const auto* executor = find_executor(node_executor_key(node))) return executor;
    return find_executor(node.manifest_node_id);
}
concurrency::TaskKind NodeExecutorRegistry::task_kind(const compiler::PlanNode& node) const {
    if (!valid_plan_identity(node)) return concurrency::TaskKind::kCpuBound;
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
    if (!valid_name(adapter_id) || !executor) return false;
    auto inserted = executors_.emplace(std::move(adapter_id), std::move(executor));
    return inserted.second;
}

const ContractAdapterExecutor* ContractAdapterExecutorRegistry::find_executor(
    std::string_view adapter_id) const {
    if (!valid_name(adapter_id)) return nullptr;
    const auto it = executors_.find(std::string(adapter_id));
    if (it == executors_.end()) return nullptr;
    return &it->second;
}

void ContractAdapterExecutorRegistry::clear() noexcept { executors_.clear(); }

}  // namespace openocean::runtime
