#include "openocean/identity/execution_identity.hpp"
/// @file dag_executor.cpp
/// @brief DAGExecutor — 完整 DAG 调度 + 缓存 + 事件链 + 失败传播。
///
/// P0 修复（第三轮审计）：
///   1. thread_pool 从 RunContext 获取（不再本地创建）。
///   2. 执行前检查 cache_store()，命中则 SkippedByCache。
///   3. 每个任务生命周期变更发出 ExecutionEvent（M06 provenance）。
///   4. 失败传播：上游失败 → 递归取消下游。
///   5. 取消分支：pending 任务也计入 result.cancelled。

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/base/status.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/concurrency/thread_pool.hpp"
#include "openocean/debug/watch_capture.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/provenance/run_snapshot_comparator.hpp"
#include "openocean/runtime/blueprint_language_runtime.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/runtime/scheduler.hpp"
#include "openocean/versioning/version_lock.hpp"


namespace openocean::runtime {
namespace detail {}
using namespace detail;
std::string node_executor_key(const compiler::PlanNode& node) {
    if (node.plugin_id.empty() || node.plugin_version.empty()) {
        return node.manifest_node_id;
    }
    return node.plugin_id + "@" + node.plugin_version + "::" + node.manifest_node_id;
}

bool NodeExecutorRegistry::register_executor(std::string manifest_node_id, NodeExecutor executor,
                                             concurrency::TaskKind kind) {
    if (manifest_node_id.empty() || !executor) return false;
    if (kind != concurrency::TaskKind::kCpuBound && kind != concurrency::TaskKind::kIoBound)
        return false;
    auto inserted = executors_.emplace(manifest_node_id, std::move(executor));
    if (inserted.second) task_kinds_.emplace(std::move(manifest_node_id), kind);
    return inserted.second;
}

const NodeExecutor* NodeExecutorRegistry::find_executor(
    std::string_view manifest_node_id) const noexcept {
    const auto it = executors_.find(std::string(manifest_node_id));
    if (it == executors_.end()) return nullptr;
    return &it->second;
}

const NodeExecutor* NodeExecutorRegistry::find_executor(
    const compiler::PlanNode& node) const noexcept {
    const auto qualified = node_executor_key(node);
    if (qualified != node.manifest_node_id) {
        if (const auto* executor = find_executor(qualified); executor != nullptr) {
            return executor;
        }
    }
    return find_executor(node.manifest_node_id);
}

concurrency::TaskKind NodeExecutorRegistry::task_kind(
    const compiler::PlanNode& node) const noexcept {
    auto found = task_kinds_.find(node_executor_key(node));
    if (found == task_kinds_.end()) found = task_kinds_.find(node.manifest_node_id);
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
