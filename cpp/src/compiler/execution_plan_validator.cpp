#include "openocean/compiler/execution_plan_validator.hpp"

#include "openocean/contracts/field_binding.hpp"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace openocean {
namespace compiler {

namespace {

[[nodiscard]] diagnostics::Diagnostic plan_error(std::string code,
                                                 std::string message,
                                                 std::string node_id = {},
                                                 std::string pin_id = {},
                                                 std::string field_path = {},
                                                 std::string suggestion = {}) {
    auto diagnostic = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    diagnostic.node_id = std::move(node_id);
    diagnostic.pin_id = std::move(pin_id);
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    return diagnostic;
}

[[nodiscard]] bool has_pin(const PlanNode& node, const std::string& pin_id) {
    auto matches = [&](const PlanPinContract& pin) {
        return pin.pin_id == pin_id;
    };
    return std::any_of(node.inputs.begin(), node.inputs.end(), matches)
        || std::any_of(node.outputs.begin(), node.outputs.end(), matches);
}

void validate_pin_contracts(const PlanNode& node,
                            std::string_view container,
                            const std::vector<PlanPinContract>& pins,
                            std::unordered_set<std::string>& seen_pin_ids,
                            std::vector<diagnostics::Diagnostic>& diagnostics) {
    for (std::size_t index = 0; index < pins.size(); ++index) {
        const auto& pin = pins[index];
        const auto base = "nodes." + node.node_id + "." + std::string(container) +
                          "[" + std::to_string(index) + "]";
        if (pin.pin_id.empty()) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-020",
                                             "ExecutionPlan pin has empty pin_id",
                                             node.node_id,
                                             {},
                                             base + ".pin_id",
                                             "Preserve every Blueprint pin id in the compiled plan."));
            continue;
        }
        if (!seen_pin_ids.insert(pin.pin_id).second) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-021",
                                             "ExecutionPlan node has duplicate pin_id",
                                             node.node_id,
                                             pin.pin_id,
                                             base + ".pin_id",
                                             "Plan pin ids must be unique inside each node."));
        }
        if (pin.kind != blueprint::PinKind::kData) continue;
        if (pin.contract_version == 0) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-022",
                                             "ExecutionPlan pin contract_version must be greater than zero",
                                             node.node_id,
                                             pin.pin_id,
                                             base + ".contract_version",
                                             "Use the schema contract version emitted by GraphCompiler."));
        }
        if (pin.schema_id.empty()) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-023",
                                             "ExecutionPlan pin schema_id is required",
                                             node.node_id,
                                             pin.pin_id,
                                             base + ".schema_id",
                                             "Preserve the payload schema id for cache and snapshot facts."));
        }
        if (pin.type_id.empty()) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-024",
                                             "ExecutionPlan pin type_id is required",
                                             node.node_id,
                                             pin.pin_id,
                                             base + ".type_id",
                                             "Preserve the runtime type id for executor input binding."));
        }
    }
}

void validate_mapping_binding(const PlanEdge& edge,
                              const contracts::FieldBinding& binding,
                              std::size_t index,
                              std::vector<diagnostics::Diagnostic>& diagnostics) {
    const auto base = "edges." + edge.edge_id + ".connection.field_bindings[" +
                      std::to_string(index) + "]";
    if (binding.target_field.empty()) {
        diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-060",
                                         "declarative mapping field binding requires target_field",
                                         edge.to_node_id,
                                         edge.to_pin_id,
                                         base + ".target_field",
                                         "Compile only complete M16 field bindings into ExecutionPlan."));
    }
    if (binding.source.type == contracts::BindingSourceType::kUnknown) {
        diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-061",
                                         "declarative mapping field binding has unknown source type",
                                         edge.to_node_id,
                                         edge.to_pin_id,
                                         base + ".source.type",
                                         "Use upstream_field, fixed_value, graph_param, runtime_param, or adapter_output."));
    }
    if (binding.source.type == contracts::BindingSourceType::kUpstreamField &&
        (binding.source.node_id.empty() || binding.source.field_path.empty())) {
        diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-062",
                                         "upstream declarative mapping requires source node and field path",
                                         edge.to_node_id,
                                         edge.to_pin_id,
                                         base + ".source",
                                         "Preserve the upstream node id and source field path."));
    }
    if ((binding.source.type == contracts::BindingSourceType::kGraphParam ||
         binding.source.type == contracts::BindingSourceType::kRuntimeParam) &&
        binding.source.parameter_name.empty()) {
        diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-063",
                                         "parameter declarative mapping requires parameter name",
                                         edge.to_node_id,
                                         edge.to_pin_id,
                                         base + ".source.parameter_name",
                                         "Preserve the graph or runtime parameter name."));
    }
    if (binding.source.type == contracts::BindingSourceType::kAdapterOutput &&
        binding.source.field_path.empty()) {
        diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-064",
                                         "adapter-output declarative mapping requires field path",
                                         edge.to_node_id,
                                         edge.to_pin_id,
                                         base + ".source.field_path",
                                         "Preserve the adapter output field path."));
    }

    auto mapping = binding.mapping.validate();
    for (auto diagnostic : mapping.diagnostics) {
        diagnostic.node_id = edge.to_node_id;
        diagnostic.pin_id = edge.to_pin_id;
        diagnostic.field_path = base + "." + diagnostic.field_path;
        diagnostics.push_back(std::move(diagnostic));
    }
}

}  // namespace

std::vector<diagnostics::Diagnostic> validate_execution_plan(
    const ExecutionPlan& plan,
    const ExecutionPlanValidationOptions& options) {
    std::vector<diagnostics::Diagnostic> diagnostics;

    if (options.require_plan_identity) {
        if (plan.id.empty()) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-001",
                                             "ExecutionPlan id is required",
                                             {}, {}, "id",
                                             "Use GraphCompiler output rather than a hand-built anonymous plan."));
        }
        if (plan.graph_id.empty()) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-002",
                                             "ExecutionPlan graph_id is required",
                                             {}, {}, "graph_id",
                                             "Preserve the Blueprint Graph id for RunSnapshot and cache facts."));
        }
    }
    if (plan.nodes.empty()) {
        diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-010",
                                         "ExecutionPlan has no nodes",
                                         {}, {}, "nodes",
                                         "Compile a non-empty Blueprint Graph before runtime execution."));
    }
    if (plan.topological_order.empty()) {
        diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-011",
                                         "ExecutionPlan missing topological_order",
                                         {}, {}, "topological_order",
                                         "Regenerate the plan with GraphCompiler."));
    }
    if (plan.version == 2U) {
        const auto simulation_status = plan.simulation.validate();
        if (!simulation_status.ok()) {
            diagnostics.push_back(plan_error(
                "OO-PLAN-VALIDATION-070", simulation_status.message(), {}, {},
                simulation_status.field_path(), simulation_status.suggestion()));
        }
        const bool fixed_domain = std::any_of(
            plan.simulation.time_domains.begin(), plan.simulation.time_domains.end(),
            [](const auto& domain) {
                return domain.mode == simulation::TimeDomainMode::kFixedStep;
            });
        if (fixed_domain && !plan.simulation.limits.end_time_ns.has_value() &&
            !plan.simulation.limits.max_steps.has_value()) {
            diagnostics.push_back(plan_error(
                "OO-PLAN-VALIDATION-076",
                "fixed-step ExecutionPlan requires an explicit horizon",
                {}, {}, "simulation.limits",
                "Set end_time_ns or max_steps before compiling the plan."));
        }
    } else if (plan.simulation.enabled) {
        diagnostics.push_back(plan_error(
            "OO-PLAN-VALIDATION-071",
            "simulation-enabled ExecutionPlan must use plan version 2",
            {}, {}, "version", "Recompile the BlueprintDocument with GraphCompiler v2."));
    }

    std::unordered_map<std::string, const PlanNode*> nodes;
    nodes.reserve(plan.nodes.size());
    for (std::size_t index = 0; index < plan.nodes.size(); ++index) {
        const auto& node = plan.nodes[index];
        const auto base = "nodes[" + std::to_string(index) + "]";
        if (node.node_id.empty()) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-012",
                                             "ExecutionPlan node has empty node_id",
                                             {}, {}, base + ".node_id",
                                             "Preserve every Blueprint node id in the compiled plan."));
        } else if (!nodes.emplace(node.node_id, &node).second) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-013",
                                             "ExecutionPlan has duplicate node_id",
                                             node.node_id,
                                             {}, base + ".node_id",
                                             "Plan node ids must be unique."));
        }
        if (options.require_executor_identity && node.manifest_node_id.empty()) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-014",
                                             "ExecutionPlan node missing manifest_node_id",
                                             node.node_id,
                                             {}, base + ".manifest_node_id",
                                             "Runtime dispatch requires a NodeManifest id."));
        }
        if (options.require_plugin_identity && node.plugin_id.empty()) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-015",
                                             "ExecutionPlan node missing plugin_id",
                                             node.node_id,
                                             {}, base + ".plugin_id",
                                             "Record the plugin identity for cache, version lock, and RunSnapshot facts."));
        }
        if (node.contract_version == 0) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-016",
                                             "ExecutionPlan node contract_version must be greater than zero",
                                             node.node_id,
                                             {}, base + ".contract_version",
                                             "Use the node manifest contract version emitted by GraphCompiler."));
        }
        if (!plan.blueprint_digest.empty() && node.configuration_digest.empty()) {
            diagnostics.push_back(plan_error(
                "OO-PLAN-VALIDATION-017",
                "Blueprint-backed PlanNode is missing configuration_digest",
                node.node_id,
                {},
                base + ".configuration_digest",
                "Compile the complete BlueprintDocument instead of a detached Graph."));
        }
        if (plan.version == 2U) {
            const auto execution_status = node.execution.validate();
            if (!execution_status.ok()) {
                diagnostics.push_back(plan_error(
                    "OO-PLAN-VALIDATION-072", execution_status.message(), node.node_id, {},
                    execution_status.field_path(), execution_status.suggestion()));
            } else if (node.execution.mode != simulation::NodeExecutionMode::kBatch) {
                const auto* domain = plan.simulation.find_time_domain(
                    node.execution.time_domain_id);
                if (domain == nullptr) {
                    diagnostics.push_back(plan_error(
                        "OO-PLAN-VALIDATION-073",
                        "scheduled PlanNode references an unknown time domain",
                        node.node_id, {}, base + ".execution.time_domain_id",
                        "Recompile against the complete Blueprint simulation contract."));
                } else if (node.execution.mode == simulation::NodeExecutionMode::kFixedStep &&
                           domain->mode != simulation::TimeDomainMode::kFixedStep) {
                    diagnostics.push_back(plan_error(
                        "OO-PLAN-VALIDATION-074",
                        "fixed-step PlanNode references a non-fixed time domain",
                        node.node_id, {}, base + ".execution.time_domain_id",
                        "Use one fixed_step time domain."));
                } else if (node.execution.mode == simulation::NodeExecutionMode::kEventDriven &&
                           domain->mode != simulation::TimeDomainMode::kDiscreteEvent) {
                    diagnostics.push_back(plan_error(
                        "OO-PLAN-VALIDATION-075",
                        "event-driven PlanNode references a non-event time domain",
                        node.node_id, {}, base + ".execution.time_domain_id",
                        "Use one discrete_event time domain."));
                }
            }
        }

        std::unordered_set<std::string> seen_pin_ids;
        seen_pin_ids.reserve(node.inputs.size() + node.outputs.size());
        validate_pin_contracts(node, "inputs", node.inputs, seen_pin_ids, diagnostics);
        validate_pin_contracts(node, "outputs", node.outputs, seen_pin_ids, diagnostics);
    }

    std::unordered_map<std::string, std::size_t> topo_index;
    std::unordered_set<std::string> topo_seen;
    topo_index.reserve(plan.topological_order.size());
    topo_seen.reserve(plan.topological_order.size());
    for (std::size_t index = 0; index < plan.topological_order.size(); ++index) {
        const auto& node_id = plan.topological_order[index];
        if (nodes.find(node_id) == nodes.end()) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-030",
                                             "topological_order references missing node",
                                             node_id,
                                             {}, "topological_order[" + std::to_string(index) + "]",
                                             "Regenerate the plan from the current graph."));
            continue;
        }
        if (!topo_seen.insert(node_id).second) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-031",
                                             "topological_order contains duplicate node",
                                             node_id,
                                             {}, "topological_order[" + std::to_string(index) + "]",
                                             "Every plan node must appear exactly once in topological_order."));
            continue;
        }
        topo_index.emplace(node_id, index);
    }
    if (!nodes.empty() && topo_seen.size() != nodes.size()) {
        diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-032",
                                         "topological_order does not cover every node",
                                         {}, {}, "topological_order",
                                         "Every PlanNode must appear exactly once in topological_order."));
    }

    std::unordered_set<std::string> edge_ids;
    edge_ids.reserve(plan.edges.size());
    for (std::size_t index = 0; index < plan.edges.size(); ++index) {
        const auto& edge = plan.edges[index];
        const auto base = "edges[" + std::to_string(index) + "]";
        if (plan.version == 2U) {
            const auto source_node = nodes.find(edge.from_node_id);
            const auto target_node = nodes.find(edge.to_node_id);
            if (source_node != nodes.end() && target_node != nodes.end() &&
                source_node->second->execution.mode != simulation::NodeExecutionMode::kBatch &&
                target_node->second->execution.mode == simulation::NodeExecutionMode::kBatch) {
                diagnostics.push_back(plan_error(
                    "OO-PLAN-VALIDATION-076",
                    "scheduled PlanNode cannot feed a batch-only PlanNode",
                    edge.to_node_id, edge.to_pin_id, base,
                    "Insert an explicit batch boundary adapter or schedule the target node."));
            }
        }
        if (edge.edge_id.empty()) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-040",
                                             "ExecutionPlan edge has empty edge_id",
                                             {}, {}, base + ".edge_id",
                                             "Preserve every Blueprint edge id in the compiled plan."));
        } else if (!edge_ids.insert(edge.edge_id).second) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-041",
                                             "ExecutionPlan has duplicate edge_id",
                                             {}, {}, base + ".edge_id",
                                             "Plan edge ids must be unique."));
        }
        if (edge.contract_version == 0) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-042",
                                             "ExecutionPlan edge contract_version must be greater than zero",
                                             edge.to_node_id,
                                             edge.to_pin_id,
                                             base + ".contract_version",
                                             "Use the edge contract version emitted by GraphCompiler."));
        }

        const auto from_it = nodes.find(edge.from_node_id);
        const auto to_it = nodes.find(edge.to_node_id);
        if (from_it == nodes.end()) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-043",
                                             "ExecutionPlan edge references missing source node",
                                             edge.from_node_id,
                                             edge.from_pin_id,
                                             base + ".from_node_id",
                                             "Regenerate the plan from the current graph."));
            continue;
        }
        if (to_it == nodes.end()) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-044",
                                             "ExecutionPlan edge references missing target node",
                                             edge.to_node_id,
                                             edge.to_pin_id,
                                             base + ".to_node_id",
                                             "Regenerate the plan from the current graph."));
            continue;
        }
        if (!has_pin(*from_it->second, edge.from_pin_id)) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-045",
                                             "ExecutionPlan edge references missing source pin",
                                             edge.from_node_id,
                                             edge.from_pin_id,
                                             base + ".from_pin_id",
                                             "Regenerate the plan from the current graph."));
        }
        if (!has_pin(*to_it->second, edge.to_pin_id)) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-046",
                                             "ExecutionPlan edge references missing target pin",
                                             edge.to_node_id,
                                             edge.to_pin_id,
                                             base + ".to_pin_id",
                                             "Regenerate the plan from the current graph."));
        }
        if (edge.kind == blueprint::EdgeKind::kData &&
            topo_index.find(edge.from_node_id) != topo_index.end() &&
            topo_index.find(edge.to_node_id) != topo_index.end() &&
            topo_index.at(edge.from_node_id) >= topo_index.at(edge.to_node_id)) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-047",
                                             "ExecutionPlan data edge violates topological_order",
                                             edge.to_node_id,
                                             edge.to_pin_id,
                                             "topological_order",
                                             "Data edge sources must appear before targets."));
        }

        if (!options.require_mapping_provenance) continue;
        if (edge.connection.resolution == PlanConnectionResolution::kRejected) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-050",
                                             "ExecutionPlan contains a rejected connection",
                                             edge.to_node_id,
                                             edge.to_pin_id,
                                             base + ".connection.resolution",
                                             "Fix the graph contract, mapping, or adapter before runtime execution."));
        }
        if (edge.connection.resolution == PlanConnectionResolution::kDeclarativeMapping) {
            if (edge.connection.field_bindings.empty()) {
                diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-051",
                                                 "declarative mapping connection has no field_bindings",
                                                 edge.to_node_id,
                                                 edge.to_pin_id,
                                                 base + ".connection.field_bindings",
                                                 "Persist the M16 edge-level field bindings into the ExecutionPlan."));
            }
            for (std::size_t binding_index = 0;
                 binding_index < edge.connection.field_bindings.size();
                 ++binding_index) {
                validate_mapping_binding(edge,
                                         edge.connection.field_bindings[binding_index],
                                         binding_index,
                                         diagnostics);
            }
        }
        if (edge.connection.resolution == PlanConnectionResolution::kAdapter &&
            edge.connection.adapter_id.empty()) {
            diagnostics.push_back(plan_error("OO-PLAN-VALIDATION-052",
                                             "adapter connection requires adapter_id",
                                             edge.to_node_id,
                                             edge.to_pin_id,
                                             base + ".connection.adapter_id",
                                             "Preserve the selected adapter id in ExecutionPlan provenance."));
        }
    }

    return diagnostics;
}

bool execution_plan_is_valid(const ExecutionPlan& plan,
                             const ExecutionPlanValidationOptions& options) {
    return validate_execution_plan(plan, options).empty();
}

}  // namespace compiler
}  // namespace openocean
