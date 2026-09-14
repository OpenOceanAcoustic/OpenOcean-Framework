#include "openocean/identity/execution_identity.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <tuple>

#include "openocean/compiler/execution_plan.hpp"
#include "openocean/identity/semantic_value.hpp"
namespace openocean {
namespace {
compiler::LanguageProgram normalized_language(const compiler::LanguageProgram& source) {
    auto program = source;
    program.digest.clear();
    for (auto& callable : program.callables) {
        std::sort(callable.nodes.begin(), callable.nodes.end(),
                  [](const auto& a, const auto& b) { return a.node_id < b.node_id; });
        std::sort(callable.edges.begin(), callable.edges.end(),
                  [](const auto& a, const auto& b) { return a.edge_id < b.edge_id; });
        for (auto& node : callable.nodes)
            for (auto* pins : {&node.inputs, &node.outputs})
                std::sort(pins->begin(), pins->end(),
                          [](const auto& a, const auto& b) { return a.pin_id < b.pin_id; });
    }
    std::sort(program.callables.begin(), program.callables.end(),
              [](const auto& a, const auto& b) { return a.asset_id < b.asset_id; });
    std::sort(program.call_sites.begin(), program.call_sites.end(),
              [](const auto& a, const auto& b) {
                  return std::tie(a.asset_id, a.node_id) < std::tie(b.asset_id, b.node_id);
              });
    std::sort(program.composite_call_sites.begin(), program.composite_call_sites.end(),
              [](const auto& a, const auto& b) {
                  return std::tie(a.asset_id, a.node_id) < std::tie(b.asset_id, b.node_id);
              });
    std::sort(program.interface_bindings.begin(), program.interface_bindings.end(),
              [](const auto& a, const auto& b) {
                  return std::tie(a.interface_asset_id, a.method_id, a.implementation_asset_id) <
                         std::tie(b.interface_asset_id, b.method_id, b.implementation_asset_id);
              });
    return program;
}
}  // namespace
namespace identity {
Result<hashing::Digest> fingerprint_language_program(const compiler::LanguageProgram& program) {
    return fingerprint_value("openocean.language_program.semantic_identity.v3",
                             normalized_language(program));
}
}  // namespace identity
}  // namespace openocean
namespace openocean::cache {
Result<Fingerprint> fingerprint_execution_plan(const compiler::ExecutionPlan& plan) {
    const auto invalid = [](std::string message) {
        return Result<Fingerprint>::Error(ErrorCode::kInvalidArgument, std::move(message));
    };
    if (plan.id.empty() || plan.graph_id.empty() || plan.nodes.empty() ||
        plan.topological_order.empty())
        return invalid("execution plan identity, nodes and order are required");
    auto normalized = plan;
    auto sort_nodes = [&](auto& nodes) -> bool {
        std::sort(nodes.begin(), nodes.end(),
                  [](const auto& a, const auto& b) { return a.node_id < b.node_id; });
        for (auto& node : nodes) {
            if (node.node_id.empty() || node.manifest_node_id.empty() || node.plugin_id.empty() ||
                node.contract_version == 0)
                return false;
            for (auto* pins : {&node.inputs, &node.outputs}) {
                std::sort(pins->begin(), pins->end(),
                          [](const auto& a, const auto& b) { return a.pin_id < b.pin_id; });
                for (const auto& pin : *pins)
                    if (pin.pin_id.empty() || (pin.kind == blueprint::PinKind::kData &&
                                               (pin.schema_id.empty() || pin.type_id.empty() ||
                                                pin.contract_version == 0)))
                        return false;
            }
        }
        return true;
    };
    auto sort_edges = [](auto& edges) {
        std::sort(edges.begin(), edges.end(),
                  [](const auto& a, const auto& b) { return a.edge_id < b.edge_id; });
    };
    if (!sort_nodes(normalized.nodes))
        return invalid("plan node or pin contract identity is incomplete");
    sort_edges(normalized.edges);
    for (const auto& edge : normalized.edges) {
        if (edge.edge_id.empty() || edge.from_node_id.empty() || edge.to_node_id.empty() ||
            edge.from_pin_id.empty() || edge.to_pin_id.empty() ||
            (edge.kind == blueprint::EdgeKind::kData &&
             (edge.schema_id.empty() || edge.from_type_id.empty() || edge.to_type_id.empty())))
            return invalid("plan edge identity is incomplete");
    }
    if (std::any_of(plan.topological_order.begin(), plan.topological_order.end(),
                    [](const auto& id) { return id.empty(); }))
        return invalid("plan order contains an empty node identity");
    for (auto& callable : normalized.language.callables) {
        if (!sort_nodes(callable.nodes))
            return invalid("callable node contract identity is incomplete");
        sort_edges(callable.edges);
    }
    std::sort(normalized.language.callables.begin(), normalized.language.callables.end(),
              [](const auto& a, const auto& b) { return a.asset_id < b.asset_id; });
    const auto language_digest = normalized.language.digest;
    normalized.language = normalized_language(normalized.language);
    normalized.language.digest = language_digest;
    nlohmann::json value = normalized;
    value.erase("blueprint_authoring_digest");
    value.erase("blueprint_revision");
    auto digest =
        identity::fingerprint_value("openocean.execution_plan.semantic_identity.v3", value);
    if (!digest.ok()) return Result<Fingerprint>::Error(digest.status());
    return Result<Fingerprint>::Ok(Fingerprint{std::move(digest).value()});
}
}  // namespace openocean::cache
