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

#include "runtime_mapping.hpp"
#include "runtime_input_binding.hpp"

namespace openocean::runtime {
namespace detail {}
using namespace detail;
namespace detail {
std::string connection_prefix(const compiler::PlanEdge& edge) {
    return "connection." + edge.edge_id;
}

std::map<std::string, std::string> connection_provenance_attributes(
    const compiler::PlanEdge& edge) {
    const auto prefix = connection_prefix(edge);
    std::map<std::string, std::string> attrs;
    attrs[prefix + ".resolution"] = std::string(compiler::to_string(edge.connection.resolution));
    attrs[prefix + ".upstream_schema_id"] = edge.connection.upstream_schema_id;
    attrs[prefix + ".upstream_schema_version"] = edge.connection.upstream_schema_version;
    attrs[prefix + ".downstream_schema_id"] = edge.connection.downstream_schema_id;
    attrs[prefix + ".downstream_schema_version"] = edge.connection.downstream_schema_version;
    attrs[prefix + ".adapter_id"] = edge.connection.adapter_id;
    attrs[prefix + ".adapter_version"] = edge.connection.adapter_version;
    attrs[prefix + ".adapter_lossy"] = edge.connection.adapter_lossy ? "true" : "false";
    attrs[prefix + ".adapter_requires_confirmation"] =
        edge.connection.adapter_requires_confirmation ? "true" : "false";
    attrs[prefix + ".field_binding_count"] = std::to_string(edge.connection.field_bindings.size());
    for (std::size_t i = 0; i < edge.connection.field_bindings.size(); ++i) {
        const auto binding_attrs = edge.connection.field_bindings[i].to_snapshot_attributes(
            prefix + ".field_bindings." + std::to_string(i));
        attrs.insert(binding_attrs.begin(), binding_attrs.end());
    }
    return attrs;
}

Status missing_upstream_payload_status(const compiler::PlanEdge& edge,
                                       const std::string& schema_id) {
    return Status::Error(
        ErrorCode::kMissingDependency, "M13 connection upstream payload is not available",
        "runtime", edge.to_node_id, edge.to_pin_id, "edges." + edge.edge_id + ".source",
        "Execute upstream node first and ensure it writes schema " + schema_id + ".");
}

Status materialize_direct_connection(const compiler::PlanEdge& edge, RunContext& ctx) {
    const auto upstream_schema = edge.connection.upstream_schema_id.empty()
                                     ? edge.schema_id
                                     : edge.connection.upstream_schema_id;
    const auto downstream_schema = edge.connection.downstream_schema_id.empty()
                                       ? edge.schema_id
                                       : edge.connection.downstream_schema_id;
    if (!ctx.has_data(edge.from_node_id, edge.from_pin_id, upstream_schema, edge.from_type_id)) {
        return missing_upstream_payload_status(edge, upstream_schema);
    }
    auto payload =
        ctx.get_data(edge.from_node_id, edge.from_pin_id, upstream_schema, edge.from_type_id);
    ctx.put_data(edge.to_node_id, edge.to_pin_id, downstream_schema, edge.to_type_id,
                 std::move(payload));
    auto attrs = connection_provenance_attributes(edge);
    attrs[connection_prefix(edge) + ".materialized"] = "true";
    ctx.merge_node_provenance_attributes(edge.to_node_id, std::move(attrs));
    return Status::Ok();
}


Status materialize_adapter_connection(const compiler::PlanEdge& edge, RunContext& ctx,
                                      const ContractAdapterExecutorRegistry* registry) {
    if (edge.connection.adapter_id.empty()) {
        return Status::Error(
            ErrorCode::kInvalidArgument, "M13 adapter connection requires adapter_id", "runtime",
            edge.to_node_id, edge.to_pin_id, "edges." + edge.edge_id + ".connection.adapter_id",
            "Regenerate the ExecutionPlan from GraphCompiler with an adapter choice.");
    }
    if (registry == nullptr) {
        return Status::Error(
            ErrorCode::kInvalidArgument, "M13 adapter executor registry is not installed",
            "runtime", edge.to_node_id, edge.to_pin_id, "contract_adapter_executor_registry",
            "Install a ContractAdapterExecutorRegistry before executing adapter connections.");
    }
    const auto* executor = registry->find_executor(edge.connection.adapter_id);
    if (executor == nullptr) {
        return Status::Error(
            ErrorCode::kInvalidArgument, "M13 adapter executor is not registered", "runtime",
            edge.to_node_id, edge.to_pin_id, "adapters." + edge.connection.adapter_id,
            "Register an executor for adapter " + edge.connection.adapter_id + ".");
    }

    auto status = (*executor)(edge, ctx);
    if (!status.ok()) return status;

    const auto downstream_schema = edge.connection.downstream_schema_id.empty()
                                       ? edge.schema_id
                                       : edge.connection.downstream_schema_id;
    if (!ctx.has_data(edge.to_node_id, edge.to_pin_id, downstream_schema, edge.to_type_id)) {
        return Status::Error(
            ErrorCode::kInvalidArgument,
            "M13 adapter did not write the expected downstream payload", "runtime", edge.to_node_id,
            edge.to_pin_id, "edges." + edge.edge_id + ".adapter_output",
            "Adapter output must match downstream schema " + downstream_schema + ".");
    }

    auto attrs = connection_provenance_attributes(edge);
    attrs[connection_prefix(edge) + ".adapter_executed"] = "true";
    ctx.merge_node_provenance_attributes(edge.to_node_id, std::move(attrs));
    return Status::Ok();
}

Status materialize_m13_edge(const compiler::PlanEdge& edge, RunContext& ctx,
                            const ContractAdapterExecutorRegistry* registry,
                            AdapterMaterializationMode mode) {
    switch (edge.connection.resolution) {
        case compiler::PlanConnectionResolution::kUnknown:
            return Status::Ok();
        case compiler::PlanConnectionResolution::kDirectBinding:
            return materialize_direct_connection(edge, ctx);
        case compiler::PlanConnectionResolution::kDeclarativeMapping:
            return materialize_declarative_mapping(edge, ctx);
        case compiler::PlanConnectionResolution::kAdapter:
            if (mode == AdapterMaterializationMode::kSkipAdapters) return Status::Ok();
            return materialize_adapter_connection(edge, ctx, registry);
        case compiler::PlanConnectionResolution::kRejected:
            return Status::Error(
                ErrorCode::kInvalidArgument, "M13 rejected connection cannot be executed",
                "runtime", edge.to_node_id, edge.to_pin_id,
                "edges." + edge.edge_id + ".connection.resolution",
                "Regenerate the ExecutionPlan with a valid direct binding, mapping, or adapter.");
    }
    return Status::Ok();
}

Status materialize_m13_inputs_for_node(const compiler::PlanNode& node,
                                       const IncomingEdgeMap& incoming_edges, RunContext& ctx,
                                       const ContractAdapterExecutorRegistry* registry,
                                       AdapterMaterializationMode mode) {
    const auto it = incoming_edges.find(node.node_id);
    if (it == incoming_edges.end()) return Status::Ok();
    for (const auto* edge : it->second) {
        if (edge == nullptr) continue;
        auto status = materialize_m13_edge(*edge, ctx, registry, mode);
        if (!status.ok()) return status;
    }
    return Status::Ok();
}

}  // namespace detail

Status materialize_plan_node_inputs(const compiler::ExecutionPlan& plan,
                                    const compiler::PlanNode& node, RunContext& context,
                                    const ContractAdapterExecutorRegistry* adapter_registry) {
    IncomingEdgeMap incoming_edges;
    for (const auto& edge : plan.edges) {
        if (edge.kind == blueprint::EdgeKind::kData && edge.to_node_id == node.node_id) {
            incoming_edges[node.node_id].push_back(&edge);
        }
    }
    return materialize_m13_inputs_for_node(node, incoming_edges, context, adapter_registry,
                                           AdapterMaterializationMode::kExecuteAdapters);
}


}  // namespace openocean::runtime
