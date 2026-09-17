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
    const auto invalid_field = [](std::string message, std::string field_path) {
        return Status::Error(ErrorCode::kInvalidArgument, std::move(message),
                             "execution_identity", {}, {}, std::move(field_path),
                             "Compile a complete, typed ExecutionPlan before fingerprinting it.");
    };
    if (plan.id.empty() || plan.graph_id.empty() || plan.nodes.empty() ||
        plan.topological_order.empty())
        return invalid("execution plan identity, nodes and order are required");
    auto normalized = plan;
    const auto sort_nodes = [&](auto& nodes, std::string_view prefix) -> Status {
        std::sort(nodes.begin(), nodes.end(),
                  [](const auto& a, const auto& b) { return a.node_id < b.node_id; });
        for (auto& node : nodes) {
            const auto node_path = std::string(prefix) + "." + node.node_id;
            if (node.node_id.empty()) return invalid_field("plan node id is empty", node_path);
            if (node.manifest_node_id.empty())
                return invalid_field("plan manifest node id is empty",
                                     node_path + ".manifest_node_id");
            if (node.plugin_id.empty())
                return invalid_field("plan plugin id is empty", node_path + ".plugin_id");
            if (node.contract_version == 0)
                return invalid_field("plan node contract version is zero",
                                     node_path + ".contract_version");
            for (const auto [pins, direction] :
                 {std::pair{&node.inputs, std::string_view{"inputs"}},
                  std::pair{&node.outputs, std::string_view{"outputs"}}}) {
                std::sort(pins->begin(), pins->end(),
                          [](const auto& a, const auto& b) { return a.pin_id < b.pin_id; });
                for (const auto& pin : *pins) {
                    const auto pin_path = node_path + "." + std::string(direction) + "." + pin.pin_id;
                    if (pin.pin_id.empty())
                        return invalid_field("plan pin id is empty", pin_path);
                    if (pin.kind != blueprint::PinKind::kData) continue;
                    if (pin.schema_id.empty())
                        return invalid_field("plan data pin schema id is empty",
                                             pin_path + ".schema_id");
                    if (pin.type_id.empty())
                        return invalid_field("plan data pin type id is empty",
                                             pin_path + ".type_id");
                    if (pin.contract_version == 0)
                        return invalid_field("plan data pin contract version is zero",
                                             pin_path + ".contract_version");
                }
            }
        }
        return Status::Ok();
    };
    auto sort_edges = [](auto& edges) {
        std::sort(edges.begin(), edges.end(),
                  [](const auto& a, const auto& b) { return a.edge_id < b.edge_id; });
    };
    if (auto status = sort_nodes(normalized.nodes, "nodes"); !status.ok())
        return Result<Fingerprint>::Error(status);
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
        if (auto status = sort_nodes(callable.nodes, "language.callables." + callable.asset_id + ".nodes");
            !status.ok())
            return Result<Fingerprint>::Error(status);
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
