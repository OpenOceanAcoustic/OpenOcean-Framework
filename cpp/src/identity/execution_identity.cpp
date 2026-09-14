#include "openocean/identity/execution_identity.hpp"
#include "openocean/identity/semantic_value.hpp"
#include "openocean/compiler/execution_plan.hpp"
#include <algorithm>
#include <nlohmann/json.hpp>
namespace openocean::cache {
Result<Fingerprint> fingerprint_execution_plan(const compiler::ExecutionPlan& plan) {
    const auto invalid = [](std::string message) {
        return Result<Fingerprint>::Error(ErrorCode::kInvalidArgument, std::move(message));
    };
    if (plan.id.empty() || plan.graph_id.empty() || plan.nodes.empty() || plan.topological_order.empty())
        return invalid("execution plan identity, nodes and order are required");
    auto normalized = plan;
    auto sort_nodes = [&](auto& nodes) -> bool {
        std::sort(nodes.begin(), nodes.end(), [](const auto& a, const auto& b) { return a.node_id < b.node_id; });
        for (auto& node : nodes) {
            if (node.node_id.empty() || node.manifest_node_id.empty() || node.plugin_id.empty() || node.contract_version == 0)
                return false;
            for (auto* pins : {&node.inputs, &node.outputs}) {
                std::sort(pins->begin(), pins->end(), [](const auto& a, const auto& b) { return a.pin_id < b.pin_id; });
                for (const auto& pin : *pins)
                    if (pin.pin_id.empty() || (pin.kind == blueprint::PinKind::kData &&
                        (pin.schema_id.empty() || pin.type_id.empty() || pin.contract_version == 0))) return false;
            }
        }
        return true;
    };
    auto sort_edges = [](auto& edges) {
        std::sort(edges.begin(), edges.end(), [](const auto& a, const auto& b) { return a.edge_id < b.edge_id; });
    };
    if (!sort_nodes(normalized.nodes)) return invalid("plan node or pin contract identity is incomplete");
    sort_edges(normalized.edges);
    for (const auto& edge : normalized.edges) {
        if (edge.edge_id.empty() || edge.from_node_id.empty() || edge.to_node_id.empty() ||
            edge.from_pin_id.empty() || edge.to_pin_id.empty() ||
            (edge.kind == blueprint::EdgeKind::kData &&
             (edge.schema_id.empty() || edge.from_type_id.empty() || edge.to_type_id.empty())))
            return invalid("plan edge identity is incomplete");
    }
    if (std::any_of(plan.topological_order.begin(), plan.topological_order.end(), [](const auto& id) { return id.empty(); }))
        return invalid("plan order contains an empty node identity");
    for (auto& callable : normalized.language.callables) {
        if (!sort_nodes(callable.nodes)) return invalid("callable node contract identity is incomplete");
        sort_edges(callable.edges);
    }
    std::sort(normalized.language.callables.begin(), normalized.language.callables.end(),
        [](const auto& a, const auto& b) { return a.asset_id < b.asset_id; });
    nlohmann::json value = normalized;
    value.erase("blueprint_authoring_digest"); value.erase("blueprint_revision");
    auto digest = identity::fingerprint_value("openocean.execution_plan.semantic_identity.v3", value);
    if (!digest.ok()) return Result<Fingerprint>::Error(digest.status());
    return Result<Fingerprint>::Ok(Fingerprint{std::move(digest).value()});
}
}
