#include "openocean/compiler/execution_plan_validator.hpp"
#include "control_data_validation.hpp"

#include "openocean/contracts/field_binding.hpp"

#include <algorithm>
#include <deque>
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

[[nodiscard]] const PlanPinContract* find_pin(
    const std::vector<PlanPinContract>& pins,
    std::string_view pin_id,
    blueprint::PinKind kind) noexcept {
    const auto it = std::find_if(pins.begin(), pins.end(), [&](const auto& pin) {
        return pin.pin_id == pin_id && pin.kind == kind;
    });
    return it == pins.end() ? nullptr : &*it;
}

void validate_hybrid_contracts(
    const ExecutionPlan& plan,
    const std::unordered_map<std::string, const PlanNode*>& nodes,
    std::vector<diagnostics::Diagnostic>& diagnostics) {
    if (plan.execution_model != blueprint::GraphExecutionModel::kHybridToken) {
        if (plan.version == 4U || plan.version == 5U) {
            diagnostics.push_back(plan_error(
                "OO-PLAN-VALIDATION-081",
                "ExecutionPlan v4/v5 must declare hybrid_token execution_model",
                {}, {}, "execution_model",
                "Recompile the Blueprint graph using its explicit execution model."));
        }
        return;
    }
    if (plan.version != 4U && plan.version != 5U) {
        diagnostics.push_back(plan_error(
            "OO-PLAN-VALIDATION-080",
            "hybrid_token ExecutionPlan must use plan version 4 or 5",
            {}, {}, "version", "Recompile the Blueprint graph with the current GraphCompiler."));
    }
    if (plan.context_schema_version != 1U) {
        diagnostics.push_back(plan_error(
            "OO-PLAN-VALIDATION-082",
            "Hybrid ExecutionPlan requires context_schema_version 1",
            {}, {}, "context_schema_version",
            "Use the versioned hierarchical context schema emitted by GraphCompiler."));
    }

    const auto entry = nodes.find(plan.control_flow.entry_node_id);
    if (plan.control_flow.entry_node_id.empty() || entry == nodes.end() ||
        entry->second->control.kind != blueprint::ControlNodeKind::kEntry) {
        diagnostics.push_back(plan_error(
            "OO-PLAN-VALIDATION-083",
            "hybrid control flow requires one valid Flow.Entry node",
            plan.control_flow.entry_node_id, {}, "control_flow.entry_node_id",
            "Compile one Framework-owned Flow.Entry node into the plan."));
    }

    std::unordered_set<std::string> successor_ids;
    std::unordered_set<std::string> target_inputs;
    std::unordered_map<std::string, std::size_t> source_fanout;
    std::unordered_map<std::string, std::vector<std::string>> outgoing;
    std::unordered_map<std::string, std::vector<const CompiledControlSuccessor*>>
        successors_by_source;
    for (std::size_t index = 0; index < plan.control_flow.successors.size(); ++index) {
        const auto& successor = plan.control_flow.successors[index];
        const auto base = "control_flow.successors[" + std::to_string(index) + "]";
        if (successor.edge_id.empty() || !successor_ids.insert(successor.edge_id).second) {
            diagnostics.push_back(plan_error(
                "OO-PLAN-VALIDATION-084",
                "hybrid control successor requires a unique edge id",
                successor.source_node_id, successor.source_pin_id, base + ".edge_id",
                "Preserve each compiled exec edge identity exactly once."));
        }
        const auto source = nodes.find(successor.source_node_id);
        const auto target = nodes.find(successor.target_node_id);
        if (source == nodes.end() || target == nodes.end()) {
            diagnostics.push_back(plan_error(
                "OO-PLAN-VALIDATION-085",
                "hybrid control successor references a missing node",
                target == nodes.end() ? successor.target_node_id : successor.source_node_id,
                {}, base,
                "Recompile the control-flow graph after resolving node references."));
            continue;
        }
        if (find_pin(source->second->outputs, successor.source_pin_id,
                     blueprint::PinKind::kExec) == nullptr ||
            find_pin(target->second->inputs, successor.target_pin_id,
                     blueprint::PinKind::kExec) == nullptr) {
            diagnostics.push_back(plan_error(
                "OO-PLAN-VALIDATION-086",
                "hybrid control successor must connect exec output to exec input",
                successor.target_node_id, successor.target_pin_id, base,
                "Connect only Framework exec sockets in the control plane."));
        }
        const auto target_key = successor.target_node_id + '\x1f' + successor.target_pin_id;
        if (!target_inputs.insert(target_key).second) {
            diagnostics.push_back(plan_error(
                "OO-PLAN-VALIDATION-087",
                "hybrid exec input has multiple incoming successors",
                successor.target_node_id, successor.target_pin_id, base,
                "Use Flow.Phi for data and one explicit control predecessor per exec input."));
        }
        const auto source_key = successor.source_node_id + '\x1f' + successor.source_pin_id;
        const auto fanout = ++source_fanout[source_key];
        if (fanout > 1U && source->second->control.kind !=
                               blueprint::ControlNodeKind::kSequence) {
            diagnostics.push_back(plan_error(
                "OO-PLAN-VALIDATION-088",
                "hybrid exec output has multiple successors without Flow.Sequence",
                successor.source_node_id, successor.source_pin_id, base,
                "Insert Flow.Sequence to make action order explicit."));
        }
        outgoing[successor.source_node_id].push_back(successor.target_node_id);
        successors_by_source[successor.source_node_id].push_back(&successor);
    }

    if (plan.version >= 5U) {
        std::unordered_set<std::string> routed_outputs;
        for (std::size_t index = 0; index < plan.control_flow.outcome_routes.size(); ++index) {
            const auto& route = plan.control_flow.outcome_routes[index];
            const auto base = "control_flow.outcome_routes[" + std::to_string(index) + "]";
            const auto source = nodes.find(route.source_node_id);
            const auto route_key = route.source_node_id + '\x1f' + route.source_pin_id;
            if (source == nodes.end() || route.source_pin_id.empty() ||
                !routed_outputs.insert(route_key).second) {
                diagnostics.push_back(plan_error(
                    "OO-PLAN-VALIDATION-095",
                    "outcome route requires a unique existing source node and exec output",
                    route.source_node_id, route.source_pin_id, base,
                    "Recompile the Blueprint and preserve one route per outcome socket."));
                continue;
            }
            const auto* pin = find_pin(source->second->outputs, route.source_pin_id,
                                       blueprint::PinKind::kExec);
            if (pin == nullptr || pin->exec.empty() ||
                pin->exec.outcome_id != route.outcome_id ||
                pin->exec.outcome_class != route.outcome_class) {
                diagnostics.push_back(plan_error(
                    "OO-PLAN-VALIDATION-096",
                    "outcome route does not match its source exec pin semantics",
                    route.source_node_id, route.source_pin_id, base,
                    "Preserve outcome_id and outcome_class from the Blueprint socket."));
                continue;
            }
            if (route.route_kind == OutcomeRouteKind::kGraphFailed &&
                route.outcome_class != blueprint::ExecOutcomeClass::kFailure) {
                diagnostics.push_back(plan_error(
                    "OO-PLAN-VALIDATION-097",
                    "only a failure outcome may use the Graph Failed route",
                    route.source_node_id, route.source_pin_id, base + ".route_kind",
                    "Classify the outlet as failure or connect an explicit successor."));
            }
            if (route.route_kind == OutcomeRouteKind::kActivationComplete &&
                !pin->exec.terminal_allowed) {
                diagnostics.push_back(plan_error(
                    "OO-PLAN-VALIDATION-098",
                    "non-terminal outcome cannot end an activation",
                    route.source_node_id, route.source_pin_id, base + ".route_kind",
                    "Connect the outlet or mark a success outcome terminal_allowed."));
            }
            if (route.route_kind == OutcomeRouteKind::kExplicitSuccessor) {
                const auto successor = std::find_if(
                    plan.control_flow.successors.begin(),
                    plan.control_flow.successors.end(),
                    [&](const CompiledControlSuccessor& candidate) {
                        return candidate.edge_id == route.successor_edge_id &&
                               candidate.source_node_id == route.source_node_id &&
                               candidate.source_pin_id == route.source_pin_id &&
                               candidate.target_node_id == route.target_node_id &&
                               candidate.target_pin_id == route.target_pin_id;
                    });
                if (successor == plan.control_flow.successors.end()) {
                    diagnostics.push_back(plan_error(
                        "OO-PLAN-VALIDATION-099",
                        "explicit outcome route does not match a compiled successor",
                        route.source_node_id, route.source_pin_id, base,
                        "Recompile the explicit exec edge without editing the plan wire."));
                }
            }
        }
        for (const auto& [node_id, node] : nodes) {
            for (const auto& pin : node->outputs) {
                if (pin.kind != blueprint::PinKind::kExec || pin.exec.empty()) continue;
                if (routed_outputs.find(node_id + '\x1f' + pin.pin_id) ==
                    routed_outputs.end()) {
                    diagnostics.push_back(plan_error(
                        "OO-PLAN-VALIDATION-100",
                        "semantic exec outcome is missing its compiled route",
                        node_id, pin.pin_id, "control_flow.outcome_routes",
                        "Recompile the Blueprint so every outcome has an explicit or default route."));
                }
            }
        }
    }

    std::unordered_map<std::string, const CompiledLoop*> loops;
    for (const auto& loop : plan.control_flow.loops) {
        const auto node_it = nodes.find(loop.node_id);
        if (loop.max_iterations == 0 || loop.max_elapsed_ms == 0 ||
            node_it == nodes.end() || node_it->second->control.kind != loop.kind ||
            (loop.kind != blueprint::ControlNodeKind::kForEach &&
             loop.kind != blueprint::ControlNodeKind::kWhile) ||
            !loops.emplace(loop.node_id, &loop).second) {
            diagnostics.push_back(plan_error(
                "OO-PLAN-VALIDATION-089",
                "hybrid loop descriptor is missing, duplicated, unbounded, or mismatched",
                loop.node_id, {}, "control_flow.loops",
                "Compile every Flow.ForEach/Flow.While with positive iteration and elapsed guards."));
        }
    }
    for (const auto& [node_id, node] : nodes) {
        if ((node->control.kind == blueprint::ControlNodeKind::kForEach ||
             node->control.kind == blueprint::ControlNodeKind::kWhile) &&
            loops.find(node_id) == loops.end()) {
            diagnostics.push_back(plan_error(
                "OO-PLAN-VALIDATION-089",
                "hybrid loop node has no compiled loop descriptor",
                node_id, {}, "control_flow.loops",
                "Recompile the complete structured loop."));
        }
        if (node->activation_mode == blueprint::NodeActivationMode::kExecAction &&
            node->control.kind != blueprint::ControlNodeKind::kEntry &&
            find_pin(node->inputs, "in", blueprint::PinKind::kExec) == nullptr &&
            node->control.kind == blueprint::ControlNodeKind::kNone) {
            diagnostics.push_back(plan_error(
                "OO-PLAN-VALIDATION-092",
                "hybrid action node requires an exec input",
                node_id, {}, "nodes." + node_id + ".inputs",
                "Expose one exec input or mark the node as pure_data."));
        }
        if (node->activation_mode == blueprint::NodeActivationMode::kPureData &&
            (node->execution.stateful || !node->execution.deterministic ||
             node->execution.mode != simulation::NodeExecutionMode::kBatch)) {
            diagnostics.push_back(plan_error(
                "OO-PLAN-VALIDATION-093",
                "pure_data node must be deterministic, stateless, and batch evaluated",
                node_id, {}, "nodes." + node_id + ".execution",
                "Use exec_action for stateful, non-deterministic, event-driven, or fixed-step work."));
        }
        if (node->control.kind == blueprint::ControlNodeKind::kPhi) {
            const auto data_inputs = std::count_if(
                node->inputs.begin(), node->inputs.end(), [](const auto& pin) {
                    return pin.kind == blueprint::PinKind::kData;
                });
            const auto data_outputs = std::count_if(
                node->outputs.begin(), node->outputs.end(), [](const auto& pin) {
                    return pin.kind == blueprint::PinKind::kData;
                });
            if (data_inputs < 2 || data_outputs != 1) {
                diagnostics.push_back(plan_error(
                    "OO-PLAN-VALIDATION-091",
                    "Flow.Phi requires at least two data inputs and exactly one data output",
                    node_id, {}, "nodes." + node_id + ".pins",
                    "Declare explicit branch inputs and one merged output."));
            }
        }
    }

    const auto reachable_from_loop_body = [&]
        (const CompiledLoop& loop, std::string_view target_node_id) {
        std::deque<std::string> pending;
        for (const auto* successor : successors_by_source[loop.node_id]) {
            if (successor->source_pin_id == loop.body_pin_id) {
                pending.push_back(successor->target_node_id);
            }
        }
        std::unordered_set<std::string> visited;
        while (!pending.empty()) {
            auto current = std::move(pending.front());
            pending.pop_front();
            if (!visited.insert(current).second) continue;
            if (current == target_node_id) return true;
            const auto node_it = nodes.find(current);
            if (node_it != nodes.end() &&
                (node_it->second->control.kind == blueprint::ControlNodeKind::kContinue ||
                 node_it->second->control.kind == blueprint::ControlNodeKind::kBreak)) {
                continue;
            }
            for (const auto* successor : successors_by_source[current]) {
                pending.push_back(successor->target_node_id);
            }
        }
        return false;
    };

    for (const auto& [node_id, node] : nodes) {
        if (node->control.kind != blueprint::ControlNodeKind::kContinue &&
            node->control.kind != blueprint::ControlNodeKind::kBreak) {
            continue;
        }
        const auto transfer_it = successors_by_source.find(node_id);
        const auto transfer_count = transfer_it == successors_by_source.end()
            ? std::size_t{0} : transfer_it->second.size();
        const CompiledControlSuccessor* transfer =
            transfer_count == 1U ? transfer_it->second.front() : nullptr;
        const CompiledLoop* loop = nullptr;
        if (transfer != nullptr) {
            const auto loop_it = loops.find(transfer->target_node_id);
            if (loop_it != loops.end()) loop = loop_it->second;
        }
        const auto expected_pin = node->control.kind == blueprint::ControlNodeKind::kContinue
            ? (loop == nullptr ? std::string_view{} : std::string_view(loop->continue_pin_id))
            : (loop == nullptr ? std::string_view{} : std::string_view(loop->break_pin_id));
        if (transfer == nullptr || loop == nullptr ||
            transfer->target_pin_id != expected_pin ||
            !reachable_from_loop_body(*loop, node_id)) {
            diagnostics.push_back(plan_error(
                "OO-PLAN-VALIDATION-094",
                "Continue or Break must return to its enclosing structured loop",
                node_id, transfer == nullptr ? std::string{} : transfer->source_pin_id,
                "control_flow.successors",
                "Recompile the structured loop and preserve its Continue/Break transfer."));
        }
    }

    if (entry != nodes.end()) {
        blueprint::Graph control_graph;
        for (const auto& plan_node : plan.nodes) {
            blueprint::Node node;
            node.id = plan_node.node_id;
            node.activation_mode = plan_node.activation_mode;
            node.control = plan_node.control;
            control_graph.nodes.push_back(std::move(node));
        }
        for (const auto& plan_edge : plan.edges) {
            if (plan_edge.kind != blueprint::EdgeKind::kData) continue;
            blueprint::Edge edge;
            edge.id = plan_edge.edge_id;
            edge.kind = blueprint::EdgeKind::kData;
            edge.from_node_id = plan_edge.from_node_id;
            edge.from_pin_id = plan_edge.from_pin_id;
            edge.to_node_id = plan_edge.to_node_id;
            edge.to_pin_id = plan_edge.to_pin_id;
            control_graph.edges.push_back(std::move(edge));
        }
        for (const auto& successor : plan.control_flow.successors) {
            blueprint::Edge edge;
            edge.id = successor.edge_id;
            edge.kind = blueprint::EdgeKind::kExec;
            edge.from_node_id = successor.source_node_id;
            edge.from_pin_id = successor.source_pin_id;
            edge.to_node_id = successor.target_node_id;
            edge.to_pin_id = successor.target_pin_id;
            control_graph.edges.push_back(std::move(edge));
        }
        auto availability = detail::validate_control_data(control_graph, entry->first);
        diagnostics.insert(diagnostics.end(), availability.begin(), availability.end());
    }

    if (entry != nodes.end()) {
        std::unordered_set<std::string> reachable;
        std::deque<std::string> pending{entry->first};
        while (!pending.empty()) {
            auto current = std::move(pending.front());
            pending.pop_front();
            if (!reachable.insert(current).second) continue;
            for (const auto& target : outgoing[current]) pending.push_back(target);
        }
        for (const auto& [node_id, node] : nodes) {
            if (node->activation_mode == blueprint::NodeActivationMode::kExecAction &&
                reachable.find(node_id) == reachable.end()) {
                diagnostics.push_back(plan_error(
                    "OO-PLAN-VALIDATION-090",
                    "hybrid action node is unreachable from Flow.Entry",
                    node_id, {}, "control_flow.successors",
                    "Connect the action to the explicit exec control plane."));
            }
        }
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
    if (plan.version == 2U ||
        ((plan.version == 4U || plan.version == 5U) && plan.simulation.enabled)) {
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
        if (plan.version == 2U ||
            ((plan.version == 4U || plan.version == 5U) && plan.simulation.enabled)) {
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

    validate_hybrid_contracts(plan, nodes, diagnostics);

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
