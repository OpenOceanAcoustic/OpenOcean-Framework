#pragma once
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/cache/cache_store.hpp"

namespace openocean::runtime::detail {
using IncomingEdgeMap = std::unordered_map<std::string, std::vector<const compiler::PlanEdge*>>;
enum class AdapterMaterializationMode : std::uint8_t { kSkipAdapters, kExecuteAdapters };

std::string connection_prefix(const compiler::PlanEdge& edge);

std::map<std::string, std::string> connection_provenance_attributes(
    const compiler::PlanEdge& edge);

Status missing_upstream_payload_status(const compiler::PlanEdge& edge,
                                       const std::string& schema_id);

Status materialize_m13_inputs_for_node(const compiler::PlanNode& node,
                                       const IncomingEdgeMap& incoming_edges, RunContext& ctx,
                                       const ContractAdapterExecutorRegistry* registry,
                                       AdapterMaterializationMode mode);
}  // namespace openocean::runtime::detail
