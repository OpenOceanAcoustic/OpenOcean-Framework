#include "openocean/compiler/graph_compiler.hpp"

#include <algorithm>
#include <deque>
#include <set>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "control_data_validation.hpp"
#include "graph_index.hpp"
#include "openocean/contracts/endpoint.hpp"

namespace openocean {
namespace compiler {

namespace {

using blueprint::ControlNodeKind;
using blueprint::Edge;
using blueprint::EdgeKind;
using Graph = detail::IndexedGraph;
using blueprint::Node;
using blueprint::Pin;
using blueprint::PinKind;
using ConnectionMap = std::unordered_map<std::string, PlanConnectionContract>;

[[nodiscard]] bool is_error(const diagnostics::Diagnostic& diagnostic) noexcept {
    return diagnostic.severity == diagnostics::Severity::kError ||
           diagnostic.severity == diagnostics::Severity::kFatal;
}

[[nodiscard]] bool is_external_input_mode(std::string_view mode) noexcept {
    return mode == "offline_file" || mode == "live_stream" || mode == "tcp" || mode == "udp" ||
           mode == "replay";
}

[[nodiscard]] bool requires_mapping(std::string_view mode) noexcept {
    return mode == "offline_file" || mode == "replay";
}

[[nodiscard]] bool is_live_input_mode(std::string_view mode) noexcept {
    return mode == "live_stream" || mode == "tcp" || mode == "udp";
}

[[nodiscard]] bool can_output_stream(std::string_view mode) noexcept {
    return mode == "output" || mode == "bidirectional";
}

[[nodiscard]] bool can_input_stream(std::string_view mode) noexcept {
    return mode == "input" || mode == "bidirectional";
}

void append_diagnostics(CompileResult& result, std::vector<diagnostics::Diagnostic> diagnostics,
                        const Edge& edge) {
    for (auto& diagnostic : diagnostics) {
        if (diagnostic.node_id.empty()) diagnostic.node_id = edge.to_node_id;
        if (diagnostic.pin_id.empty()) diagnostic.pin_id = edge.to_pin_id;
        result.diagnostics.push_back(std::move(diagnostic));
    }
}

void append_contract_diagnostics(CompileResult& result,
                                 const contracts::ContractValidationResult& validation,
                                 const Edge& edge) {
    for (auto diagnostic : validation.diagnostics) {
        if (diagnostic.node_id.empty()) diagnostic.node_id = edge.to_node_id;
        if (diagnostic.pin_id.empty()) diagnostic.pin_id = edge.to_pin_id;
        result.diagnostics.push_back(std::move(diagnostic));
    }
}

[[nodiscard]] PlanPinContract plan_pin_from_pin(const Pin& pin) {
    return PlanPinContract{
        .pin_id = pin.id,
        .schema_id = pin.schema_id,
        .contract_version = pin.contract_version,
        .type_id = pin.type_id,
        .adapter_id = pin.adapter_id,
        .dataset_mapping_id = pin.dataset_mapping_id,
        .kind = pin.kind,
        .exec = pin.exec,
        .contract_schema_json = {},
    };
}

[[nodiscard]] PlanNode plan_node_from_node(const Node& node) {
    PlanNode plan_node;
    plan_node.node_id = node.id;
    plan_node.manifest_node_id = node.manifest_node_id;
    plan_node.plugin_id = node.plugin_id;
    plan_node.plugin_version = node.plugin_version;
    plan_node.abi_version = node.abi_version;
    plan_node.contract_version = node.contract_version;
    plan_node.adapter_id = node.adapter_id;
    plan_node.adapter_version = node.adapter_version;
    plan_node.dataset_mapping_id = node.dataset_mapping_id;
    plan_node.input_mode = node.input_mode;
    plan_node.streaming_mode = node.streaming_mode;
    plan_node.control = node.control;
    plan_node.language = node.language;
    plan_node.execution = node.execution;
    plan_node.activation_mode = node.activation_mode;
    for (const auto& pin : node.inputs) plan_node.inputs.push_back(plan_pin_from_pin(pin));
    for (const auto& pin : node.outputs) plan_node.outputs.push_back(plan_pin_from_pin(pin));
    return plan_node;
}

[[nodiscard]] PlanEdge plan_edge_from_edge(const Edge& edge, const Pin& source_pin,
                                           const Pin& target_pin,
                                           const ConnectionMap& connections) {
    PlanEdge plan_edge;
    plan_edge.edge_id = edge.id;
    plan_edge.from_node_id = edge.from_node_id;
    plan_edge.from_pin_id = edge.from_pin_id;
    plan_edge.to_node_id = edge.to_node_id;
    plan_edge.to_pin_id = edge.to_pin_id;
    plan_edge.kind = edge.kind;
    plan_edge.schema_id =
        target_pin.schema_id.empty() ? source_pin.schema_id : target_pin.schema_id;
    plan_edge.contract_version = target_pin.contract_version;
    plan_edge.from_type_id = source_pin.type_id;
    plan_edge.to_type_id = target_pin.type_id;
    if (auto it = connections.find(edge.id); it != connections.end()) {
        plan_edge.connection = it->second;
    } else if (!edge.field_bindings.empty()) {
        plan_edge.connection.resolution = PlanConnectionResolution::kDeclarativeMapping;
        plan_edge.connection.upstream_schema_id = source_pin.schema_id;
        plan_edge.connection.downstream_schema_id = target_pin.schema_id;
        plan_edge.connection.field_bindings = edge.field_bindings;
    }
    for (auto& binding : plan_edge.connection.field_bindings) {
        auto status = contracts::prepare_binding_paths(binding);
        if (!status.ok()) throw std::invalid_argument(status.message());
    }
    return plan_edge;
}

[[nodiscard]] std::vector<std::string> topological_sort(const Graph& graph, CompileResult& result,
                                                        bool data_edges_only) {
    std::unordered_map<std::string, std::size_t> indegree;
    std::unordered_map<std::string, std::vector<std::string>> outgoing;
    for (const auto& node : graph.nodes) {
        indegree.emplace(node.id, 0);
    }
    for (const auto& edge : graph.edges) {
        if (edge.kind == EdgeKind::kEvent || (data_edges_only && edge.kind != EdgeKind::kData))
            continue;
        if (indegree.find(edge.from_node_id) == indegree.end() ||
            indegree.find(edge.to_node_id) == indegree.end()) {
            continue;
        }
        outgoing[edge.from_node_id].push_back(edge.to_node_id);
        ++indegree[edge.to_node_id];
    }

    std::deque<std::string> ready;
    for (const auto& node : graph.nodes) {
        if (indegree[node.id] == 0) ready.push_back(node.id);
    }

    std::vector<std::string> order;
    while (!ready.empty()) {
        const auto node_id = ready.front();
        ready.pop_front();
        order.push_back(node_id);
        for (const auto& target_id : outgoing[node_id]) {
            auto& degree = indegree[target_id];
            if (degree == 0) continue;
            --degree;
            if (degree == 0) ready.push_back(target_id);
        }
    }

    if (order.size() != graph.nodes.size()) {
        result.add_error("OO-COMPILER-GRAPH-004",
                         "graph contains a cycle and cannot be compiled into a DAG execution plan",
                         {}, {}, "edges",
                         "Break the data/exec cycle or model iteration with a Control node that "
                         "has a stop condition.");
        order.clear();
    }
    return order;
}

[[nodiscard]] bool is_loop_kind(ControlNodeKind kind) noexcept {
    return kind == ControlNodeKind::kForEach || kind == ControlNodeKind::kWhile;
}

[[nodiscard]] bool is_structured_loop_return_edge(const Graph& graph, const Edge& edge) {
    if (edge.kind != EdgeKind::kExec) return false;
    const auto* source = graph.find_node(edge.from_node_id);
    const auto* target = graph.find_node(edge.to_node_id);
    if (source == nullptr || target == nullptr || !is_loop_kind(target->control.kind)) {
        return false;
    }
    return (source->control.kind == ControlNodeKind::kContinue && edge.to_pin_id == "continue") ||
           (source->control.kind == ControlNodeKind::kBreak && edge.to_pin_id == "break");
}

// Dominators are computed on the control graph with structured backedges removed.
// Data dependencies have their own DAG: a lazy pure node does not make values
// from an unexecuted action available on another control path.
void validate_control_data_availability(const Graph& graph, const std::string& entry,
                                        CompileResult& result) {
    using NodeSet = std::set<std::string>;
    std::unordered_map<std::string, std::vector<std::string>> predecessors;
    std::unordered_map<std::string, std::vector<std::string>> successors;
    for (const auto& edge : graph.edges) {
        if (edge.kind != EdgeKind::kExec || is_structured_loop_return_edge(graph, edge)) continue;
        predecessors[edge.to_node_id].push_back(edge.from_node_id);
        successors[edge.from_node_id].push_back(edge.to_node_id);
    }
    NodeSet reachable;
    std::deque<std::string> pending{entry};
    while (!pending.empty()) {
        auto current = pending.front();
        pending.pop_front();
        if (!reachable.insert(current).second) continue;
        for (const auto& next : successors[current]) pending.push_back(next);
    }
    std::map<std::string, std::size_t> indices;
    for (const auto& node : reachable) indices.emplace(node, indices.size());
    const detail::NodeBits all(indices, true);
    std::unordered_map<std::string, detail::NodeBits> dominators;
    for (const auto& node : reachable) {
        auto bits = node == entry ? detail::NodeBits(indices) : all;
        if (node == entry) bits.insert(entry);
        dominators.emplace(node, std::move(bits));
    }
    std::deque<std::string> work(reachable.begin(), reachable.end());
    NodeSet queued = reachable;
    while (!work.empty()) {
        graph.check();
        auto node = work.front();
        work.pop_front();
        queued.erase(node);
        if (node == entry) continue;
        auto next = all;
        for (const auto& predecessor : predecessors[node])
            if (reachable.contains(predecessor)) next.intersect(dominators.at(predecessor));
        next.insert(node);
        if (next != dominators.at(node)) {
            dominators.at(node) = std::move(next);
            for (const auto& successor : successors[node])
                if (queued.insert(successor).second) work.push_back(successor);
        }
    }
    // Dominance describes control reachability, but not successful production:
    // failed outlets do not publish their source's outputs. Sequence additionally
    // guarantees that its earlier *direct* successors activate before later ones
    // in the FIFO scheduler; it does not await their transitive descendants.
    std::unordered_map<std::string, std::vector<const Edge*>> incoming_edges;
    std::unordered_map<std::string, std::vector<const Edge*>> sequence_edges;
    const auto failure_edge = [&](const Edge& edge) {
        const auto* source = graph.find_node(edge.from_node_id);
        if (source == nullptr) return false;
        const auto pin =
            std::find_if(source->outputs.begin(), source->outputs.end(),
                         [&](const auto& output) { return output.id == edge.from_pin_id; });
        if (pin != source->outputs.end() &&
            pin->exec.outcome_class == blueprint::ExecOutcomeClass::kFailure)
            return true;
        // Preserve the runtime's legacy untyped failed outlet compatibility.
        const bool typed_failure =
            std::any_of(source->outputs.begin(), source->outputs.end(), [](const auto& output) {
                return output.exec.outcome_class == blueprint::ExecOutcomeClass::kFailure;
            });
        return !typed_failure && edge.from_pin_id == "failed";
    };
    for (const auto& edge : graph.edges) {
        if (edge.kind != EdgeKind::kExec || is_structured_loop_return_edge(graph, edge)) continue;
        incoming_edges[edge.to_node_id].push_back(&edge);
        const auto* source = graph.find_node(edge.from_node_id);
        if (source != nullptr && source->control.kind == ControlNodeKind::kSequence)
            sequence_edges[source->id].push_back(&edge);
    }
    for (auto& [_, edges] : sequence_edges) {
        std::sort(edges.begin(), edges.end(), [](const auto* lhs, const auto* rhs) {
            return std::tie(lhs->from_pin_id, lhs->id, lhs->to_node_id) <
                   std::tie(rhs->from_pin_id, rhs->id, rhs->to_node_id);
        });
    }
    std::unordered_map<std::string, detail::NodeBits> available_before;
    for (const auto& node : reachable)
        available_before.emplace(node, node == entry ? detail::NodeBits(indices) : all);
    const auto available_on_edge = [&](const Edge& edge) {
        auto available = available_before[edge.from_node_id];
        if (failure_edge(edge))
            available.erase(edge.from_node_id);
        else
            available.insert(edge.from_node_id);
        if (const auto ordered = sequence_edges.find(edge.from_node_id);
            ordered != sequence_edges.end()) {
            for (const auto* earlier : ordered->second) {
                if (earlier == &edge) break;
                const auto* producer = graph.find_node(earlier->to_node_id);
                // A recovered failure leaves already queued siblings runnable.
                // Therefore that sibling's output is not definitely produced.
                const bool can_recover =
                    std::any_of(graph.edges.begin(), graph.edges.end(), [&](const auto& route) {
                        return route.kind == EdgeKind::kExec &&
                               route.from_node_id == earlier->to_node_id && failure_edge(route);
                    });
                if (producer != nullptr && producer->control.kind == ControlNodeKind::kNone &&
                    producer->activation_mode == blueprint::NodeActivationMode::kExecAction &&
                    !can_recover)
                    available.insert(producer->id);
            }
        }
        return available;
    };
    work.assign(reachable.begin(), reachable.end());
    queued = reachable;
    while (!work.empty()) {
        graph.check();
        auto node = work.front();
        work.pop_front();
        queued.erase(node);
        if (node == entry) continue;
        auto next = all;
        for (const auto* edge : incoming_edges[node])
            if (reachable.contains(edge->from_node_id)) next.intersect(available_on_edge(*edge));
        if (next != available_before.at(node)) {
            available_before.at(node) = std::move(next);
            for (const auto& successor : successors[node])
                if (queued.insert(successor).second) work.push_back(successor);
        }
    }
    const auto in_loop_body = [&](const Node& loop, const std::string& target) {
        std::deque<std::string> frontier;
        const auto body_pin = loop.control.body_entry_pin_id.empty()
                                  ? std::string("body")
                                  : loop.control.body_entry_pin_id;
        for (const auto& edge : graph.edges) {
            if (edge.kind == EdgeKind::kExec && edge.from_node_id == loop.id &&
                edge.from_pin_id == body_pin)
                frontier.push_back(edge.to_node_id);
        }
        NodeSet visited;
        while (!frontier.empty()) {
            const auto current = frontier.front();
            frontier.pop_front();
            if (!visited.insert(current).second) continue;
            if (current == target) return true;
            const auto* node = graph.find_node(current);
            if (node == nullptr || node->control.kind == ControlNodeKind::kContinue ||
                node->control.kind == ControlNodeKind::kBreak ||
                node->control.kind == ControlNodeKind::kReturn)
                continue;
            for (const auto& next : successors[current]) frontier.push_back(next);
        }
        return false;
    };
    // A transfer belongs to the innermost dominating loop, not merely any loop
    // from which the transfer happens to be reachable.
    for (const auto& node : graph.nodes) {
        if (node.control.kind != ControlNodeKind::kContinue &&
            node.control.kind != ControlNodeKind::kBreak)
            continue;
        const Node* owner = nullptr;
        for (const auto& candidate : graph.nodes) {
            if (!is_loop_kind(candidate.control.kind) ||
                !dominators[node.id].contains(candidate.id) || !in_loop_body(candidate, node.id))
                continue;
            if (owner == nullptr || dominators[candidate.id].contains(owner->id))
                owner = &candidate;
        }
        for (const auto& edge : graph.edges) {
            if (edge.kind == EdgeKind::kExec && edge.from_node_id == node.id &&
                (owner == nullptr || edge.to_node_id != owner->id)) {
                result.add_error("OO-COMPILER-HYBRID-011",
                                 "loop transfer escapes its innermost enclosing loop", node.id,
                                 edge.from_pin_id, "edges." + edge.id,
                                 "Return to the innermost loop; use an explicit outer-loop "
                                 "decision after completion.");
            }
        }
    }
    for (const auto& consumer : graph.nodes) {
        if (consumer.activation_mode != blueprint::NodeActivationMode::kExecAction ||
            !reachable.contains(consumer.id))
            continue;
        if (consumer.control.kind == ControlNodeKind::kPhi) {
            // Phi selects an already produced value, unlike lazy ordinary inputs.
            for (const auto* incoming : incoming_edges[consumer.id]) {
                if (!reachable.contains(incoming->from_node_id)) continue;
                const auto produced = available_on_edge(*incoming);
                std::size_t available = 0;
                for (const auto& edge : graph.edges) {
                    if (edge.kind != EdgeKind::kData || edge.to_node_id != consumer.id) continue;
                    const auto* source = graph.find_node(edge.from_node_id);
                    if (source != nullptr &&
                        source->activation_mode == blueprint::NodeActivationMode::kExecAction &&
                        produced.contains(source->id))
                        ++available;
                }
                if (available != 1)
                    result.add_error(
                        "OO-COMPILER-HYBRID-013",
                        "Phi requires exactly one produced input on every incoming control path",
                        consumer.id, {}, "nodes." + consumer.id + ".inputs",
                        "Bind one branch-local action output per incoming path and merge "
                        "explicitly.");
            }
            continue;
        }
        NodeSet checked;
        std::deque<std::string> dependencies{consumer.id};
        while (!dependencies.empty()) {
            const auto target = dependencies.front();
            dependencies.pop_front();
            if (!checked.insert(target).second) continue;
            for (const auto& edge : graph.edges) {
                if (edge.kind != EdgeKind::kData || edge.to_node_id != target) continue;
                const auto* source = graph.find_node(edge.from_node_id);
                if (source == nullptr) continue;
                if (source->activation_mode == blueprint::NodeActivationMode::kPureData) {
                    dependencies.push_back(source->id);
                } else if (source->id == consumer.id ||
                           !available_before[consumer.id].contains(source->id) ||
                           (is_loop_kind(source->control.kind) &&
                            !in_loop_body(*source, consumer.id))) {
                    result.add_error("OO-COMPILER-HYBRID-012",
                                     "data producer is not available on every control path to the "
                                     "consuming activation",
                                     consumer.id, edge.to_pin_id, "edges." + edge.id,
                                     "Move the producer before the branch or merge branch-local "
                                     "values with Flow.Phi.");
                }
            }
        }
    }
}

CompiledControlFlow compile_control_flow(const Graph& graph, CompileResult& result) {
    CompiledControlFlow control_flow;
    if (graph.execution_model != blueprint::GraphExecutionModel::kHybridToken) {
        return control_flow;
    }

    std::vector<std::string> entries;
    std::unordered_map<std::string, std::vector<std::string>> outgoing;
    std::unordered_map<std::string, std::size_t> indegree;
    std::map<contracts::Endpoint, std::size_t> output_fanout;
    for (const auto& node : graph.nodes) {
        indegree.emplace(node.id, 0);
        if (node.control.kind == ControlNodeKind::kEntry) entries.push_back(node.id);
        if (node.activation_mode == blueprint::NodeActivationMode::kPureData &&
            (node.execution.stateful || !node.execution.deterministic ||
             node.execution.mode != simulation::NodeExecutionMode::kBatch)) {
            result.add_error("OO-COMPILER-HYBRID-008",
                             "pure_data node must be deterministic, stateless, and batch evaluated",
                             node.id, {}, "nodes." + node.id + ".execution",
                             "Use exec_action for stateful, non-deterministic, event-driven, or "
                             "fixed-step work.");
        }
        if (is_loop_kind(node.control.kind)) {
            if (node.control.max_iterations == 0 || node.control.max_elapsed_ms == 0) {
                result.add_error("OO-COMPILER-HYBRID-006",
                                 "hybrid loop requires both iteration and elapsed-time guards",
                                 node.id, {}, "nodes." + node.id + ".control",
                                 "Set positive max_iterations and max_elapsed_ms values.");
            }
            control_flow.loops.push_back(CompiledLoop{
                .node_id = node.id,
                .kind = node.control.kind,
                .max_iterations = node.control.max_iterations,
                .max_elapsed_ms = node.control.max_elapsed_ms,
                .parameter_pin_id = node.control.parameter_pin_id,
                .condition_pin_id = node.control.condition_pin_id,
                .body_pin_id = node.control.body_entry_pin_id.empty()
                                   ? std::string("body")
                                   : node.control.body_entry_pin_id,
            });
        }
    }
    if (entries.size() != 1) {
        result.add_error("OO-COMPILER-HYBRID-001",
                         "hybrid graph requires exactly one Flow.Entry node", {}, {}, "nodes",
                         "Add one Framework Flow.Entry node to the control plane.");
        return control_flow;
    }
    control_flow.entry_node_id = entries.front();

    for (const auto& edge : graph.edges) {
        if (edge.kind != EdgeKind::kExec) continue;
        control_flow.successors.push_back(CompiledControlSuccessor{
            .edge_id = edge.id,
            .source_node_id = edge.from_node_id,
            .source_pin_id = edge.from_pin_id,
            .target_node_id = edge.to_node_id,
            .target_pin_id = edge.to_pin_id,
        });
        const auto fanout_key = contracts::Endpoint{contracts::NodeId(edge.from_node_id),
                                                    contracts::PinId(edge.from_pin_id)};
        const auto fanout = ++output_fanout[fanout_key];
        const auto* source = graph.find_node(edge.from_node_id);
        if (fanout > 1 &&
            (source == nullptr || source->control.kind != ControlNodeKind::kSequence)) {
            result.add_error("OO-COMPILER-HYBRID-002",
                             "exec output has multiple successors without Flow.Sequence",
                             edge.from_node_id, edge.from_pin_id, "edges." + edge.id,
                             "Insert Flow.Sequence to make execution order explicit.");
        }
        if (is_structured_loop_return_edge(graph, edge)) continue;
        outgoing[edge.from_node_id].push_back(edge.to_node_id);
        ++indegree[edge.to_node_id];
    }

    for (const auto& node : graph.nodes) {
        for (const auto& pin : node.outputs) {
            if (pin.kind != PinKind::kExec || pin.exec.empty()) continue;
            const auto edge_it =
                std::find_if(graph.edges.begin(), graph.edges.end(), [&](const Edge& edge) {
                    return edge.kind == EdgeKind::kExec && edge.from_node_id == node.id &&
                           edge.from_pin_id == pin.id;
                });
            CompiledOutcomeRoute route;
            route.source_node_id = node.id;
            route.source_pin_id = pin.id;
            route.outcome_id = pin.exec.outcome_id;
            route.outcome_class = pin.exec.outcome_class;
            if (edge_it != graph.edges.end()) {
                route.route_kind = OutcomeRouteKind::kExplicitSuccessor;
                route.successor_edge_id = edge_it->id;
                route.target_node_id = edge_it->to_node_id;
                route.target_pin_id = edge_it->to_pin_id;
            } else if (pin.exec.outcome_class == blueprint::ExecOutcomeClass::kFailure) {
                route.route_kind = OutcomeRouteKind::kGraphFailed;
            } else if (pin.exec.terminal_allowed) {
                route.route_kind = OutcomeRouteKind::kActivationComplete;
            } else {
                result.add_error(
                    "OO-COMPILER-HYBRID-010",
                    "non-terminal execution outcome requires an explicit successor", node.id,
                    pin.id, "nodes." + node.id + ".outputs." + pin.id,
                    "Connect this execution outcome or mark a successful outcome as terminal.");
                continue;
            }
            control_flow.outcome_routes.push_back(std::move(route));
        }
    }

    const auto reachable_from = [&](const std::string& start, const std::string& target) {
        std::unordered_set<std::string> visited;
        std::deque<std::string> pending{start};
        while (!pending.empty()) {
            auto current = std::move(pending.front());
            pending.pop_front();
            if (!visited.insert(current).second) continue;
            if (current == target) return true;
            const auto successors = outgoing.find(current);
            if (successors == outgoing.end()) continue;
            for (const auto& successor : successors->second) pending.push_back(successor);
        }
        return false;
    };

    std::set<std::string> paired_joins;
    for (const auto& fork : graph.nodes) {
        if (fork.control.kind != ControlNodeKind::kParallelFork) continue;
        std::vector<std::pair<std::string, std::string>> branch_starts;
        for (const auto& edge : graph.edges) {
            if (edge.kind == EdgeKind::kExec && edge.from_node_id == fork.id) {
                branch_starts.emplace_back(edge.from_pin_id, edge.to_node_id);
            }
        }
        std::sort(branch_starts.begin(), branch_starts.end());
        const bool stable_branches = branch_starts.size() >= 2U &&
            std::adjacent_find(branch_starts.begin(), branch_starts.end(), [](const auto& lhs,
                                                                             const auto& rhs) {
                return lhs.first.empty() || lhs.first == rhs.first;
            }) == branch_starts.end();
        if (!stable_branches) {
            result.add_error("OO-COMPILER-PARALLEL-001",
                             "ParallelFork requires at least two unique connected branch outputs",
                             fork.id, {}, "nodes." + fork.id + ".outputs",
                             "Connect each stable branch id exactly once.");
            continue;
        }
        std::vector<std::string> branch_ids;
        for (const auto& [branch_id, unused] : branch_starts) {
            (void)unused;
            branch_ids.push_back(branch_id);
        }
        std::vector<const blueprint::Node*> joins;
        for (const auto& candidate : graph.nodes) {
            if (candidate.control.kind != ControlNodeKind::kParallelJoin) continue;
            std::vector<std::string> join_branches;
            for (const auto& edge : graph.edges) {
                if (edge.kind == EdgeKind::kExec && edge.to_node_id == candidate.id)
                    join_branches.push_back(edge.to_pin_id);
            }
            std::sort(join_branches.begin(), join_branches.end());
            if (join_branches != branch_ids) continue;
            const bool reachable = std::all_of(
                branch_starts.begin(), branch_starts.end(), [&](const auto& branch) {
                    return reachable_from(branch.second, candidate.id);
                });
            if (reachable) joins.push_back(&candidate);
        }
        if (joins.size() != 1U || paired_joins.contains(joins.front()->id)) {
            result.add_error("OO-COMPILER-PARALLEL-002",
                             "ParallelFork must have one reachable, unshared ParallelJoin with the same branch ids",
                             fork.id, {}, "nodes." + fork.id + ".control",
                             "Match fork outputs and join inputs by stable branch id.");
            continue;
        }
        std::map<std::string, std::string> state_writer_branches;
        bool branch_paths_valid = true;
        for (const auto& [branch_id, branch_start] : branch_starts) {
            std::deque<std::string> pending{branch_start};
            std::unordered_set<std::string> visited;
            bool reached_join = false;
            while (!pending.empty()) {
                auto current = std::move(pending.front());
                pending.pop_front();
                if (!visited.insert(current).second) continue;
                if (current == joins.front()->id) {
                    reached_join = true;
                    continue;
                }
                const auto* branch_node = graph.find_node(current);
                if (branch_node == nullptr) continue;
                if (branch_node->language.kind == blueprint::LanguageNodeKind::kStateWrite &&
                    !branch_node->language.state_id.empty()) {
                    const auto [owner, inserted] = state_writer_branches.emplace(
                        branch_node->language.state_id, branch_id);
                    if (!inserted && owner->second != branch_id) {
                        result.add_error(
                            "OO-COMPILER-PARALLEL-005",
                            "parallel branches cannot write the same StateCell before Join",
                            branch_node->id, {}, "nodes." + branch_node->id + ".language.state_id",
                            "Write branch-local values and merge explicitly after ParallelJoin.");
                        branch_paths_valid = false;
                    }
                }
                const auto successors = outgoing.find(current);
                if (successors == outgoing.end() || successors->second.empty() ||
                    branch_node->control.kind == ControlNodeKind::kReturn) {
                    result.add_error(
                        "OO-COMPILER-PARALLEL-004",
                        "parallel branch has an unpaired exit before its ParallelJoin",
                        branch_node->id, {}, "nodes." + branch_node->id + ".control",
                        "Route every successful branch path to the paired ParallelJoin.");
                    branch_paths_valid = false;
                    continue;
                }
                for (const auto& successor : successors->second) pending.push_back(successor);
            }
            if (!reached_join) branch_paths_valid = false;
        }
        if (!branch_paths_valid) continue;
        paired_joins.insert(joins.front()->id);
        control_flow.parallel_groups.push_back(CompiledParallelGroup{
            .group_id = "parallel:" + fork.id + ":" + joins.front()->id,
            .fork_node_id = fork.id,
            .join_node_id = joins.front()->id,
            .branch_ids = std::move(branch_ids),
        });
    }
    for (const auto& node : graph.nodes) {
        if (node.control.kind == ControlNodeKind::kParallelJoin &&
            !paired_joins.contains(node.id)) {
            result.add_error("OO-COMPILER-PARALLEL-003",
                             "ParallelJoin is not paired with a reachable ParallelFork", node.id,
                             {}, "nodes." + node.id + ".control",
                             "Use matching stable branch ids on one fork/join pair.");
        }
    }

    for (const auto& node : graph.nodes) {
        if (node.control.kind != ControlNodeKind::kContinue &&
            node.control.kind != ControlNodeKind::kBreak) {
            continue;
        }
        std::vector<const Edge*> transfers;
        for (const auto& edge : graph.edges) {
            if (edge.kind == EdgeKind::kExec && edge.from_node_id == node.id) {
                transfers.push_back(&edge);
            }
        }
        bool valid =
            transfers.size() == 1 && is_structured_loop_return_edge(graph, *transfers.front());
        if (valid) {
            const auto* loop = graph.find_node(transfers.front()->to_node_id);
            const auto body_pin = loop->control.body_entry_pin_id.empty()
                                      ? std::string("body")
                                      : loop->control.body_entry_pin_id;
            valid = std::any_of(graph.edges.begin(), graph.edges.end(), [&](const Edge& edge) {
                return edge.kind == EdgeKind::kExec && edge.from_node_id == loop->id &&
                       edge.from_pin_id == body_pin && reachable_from(edge.to_node_id, node.id);
            });
        }
        if (!valid) {
            result.add_error("OO-COMPILER-HYBRID-007",
                             "Continue or Break must return to the enclosing structured loop",
                             node.id,
                             transfers.empty() ? std::string{} : transfers.front()->from_pin_id,
                             "nodes." + node.id + ".control",
                             "Connect Flow.Continue to Loop.continue or Flow.Break to Loop.break "
                             "within the same loop body.");
        }
    }

    for (const auto& loop : graph.nodes) {
        if (!is_loop_kind(loop.control.kind)) continue;
        const auto body_pin = loop.control.body_entry_pin_id.empty()
                                  ? std::string("body")
                                  : loop.control.body_entry_pin_id;
        std::deque<std::string> pending;
        for (const auto& edge : graph.edges) {
            if (edge.kind == EdgeKind::kExec && edge.from_node_id == loop.id &&
                edge.from_pin_id == body_pin) {
                pending.push_back(edge.to_node_id);
            }
        }
        bool complete = !pending.empty();
        std::string dead_end;
        std::unordered_set<std::string> visited;
        while (!pending.empty()) {
            auto current = std::move(pending.front());
            pending.pop_front();
            if (!visited.insert(current).second) continue;
            const auto* node = graph.find_node(current);
            if (node == nullptr) continue;
            if (node->control.kind == ControlNodeKind::kContinue ||
                node->control.kind == ControlNodeKind::kBreak ||
                node->control.kind == ControlNodeKind::kReturn) {
                continue;
            }
            const auto successors = outgoing.find(current);
            if (successors == outgoing.end() || successors->second.empty()) {
                complete = false;
                dead_end = current;
                break;
            }
            for (const auto& successor : successors->second) pending.push_back(successor);
        }
        if (!complete) {
            result.add_error(
                "OO-COMPILER-HYBRID-009",
                "loop body path does not end at Continue, Break, or Return",
                dead_end.empty() ? loop.id : dead_end, {}, "nodes." + loop.id + ".control.body",
                "Connect every loop body path to Flow.Continue, Flow.Break, or Flow.Return.");
        }
    }

    std::deque<std::string> ready;
    for (const auto& [node_id, degree] : indegree) {
        if (degree == 0) ready.push_back(node_id);
    }
    std::size_t visited = 0;
    while (!ready.empty()) {
        const auto node_id = ready.front();
        ready.pop_front();
        ++visited;
        for (const auto& target : outgoing[node_id]) {
            auto& degree = indegree[target];
            if (degree > 0) {
                --degree;
                if (degree == 0) ready.push_back(target);
            }
        }
    }
    if (visited != graph.nodes.size()) {
        result.add_error("OO-COMPILER-HYBRID-003",
                         "hybrid control plane contains an unstructured exec cycle", {}, {},
                         "edges",
                         "Route loop bodies through Flow.Continue and the loop continue input.");
    }

    std::unordered_set<std::string> reachable;
    std::deque<std::string> frontier{control_flow.entry_node_id};
    while (!frontier.empty()) {
        const auto node_id = frontier.front();
        frontier.pop_front();
        if (!reachable.insert(node_id).second) continue;
        for (const auto& target : outgoing[node_id]) frontier.push_back(target);
    }
    for (const auto& node : graph.nodes) {
        if (node.activation_mode == blueprint::NodeActivationMode::kExecAction &&
            reachable.find(node.id) == reachable.end()) {
            result.add_error("OO-COMPILER-HYBRID-004", "exec action is unreachable from Flow.Entry",
                             node.id, {}, "nodes." + node.id,
                             "Connect the action to the explicit exec control plane.");
        }
    }
    validate_control_data_availability(graph, control_flow.entry_node_id, result);
    return control_flow;
}

void validate_pin_contracts(const Graph& graph, CompileResult& result) {
    for (std::size_t node_index = 0; node_index < graph.nodes.size(); ++node_index) {
        const auto& node = graph.nodes[node_index];
        if (node.contract_version == 0) {
            result.add_error("OO-COMPILER-NODE-001",
                             "node contract_version must be greater than zero", node.id, {},
                             "nodes[" + std::to_string(node_index) + "].contract_version",
                             "Use the manifest contract version declared by M02.");
        }
        auto validate_pin = [&](const Pin& pin, const std::string& field_path) {
            if (pin.kind != PinKind::kData) return;
            if (pin.schema_id.empty()) {
                result.add_error("OO-COMPILER-PIN-001", "data pin schema_id is required", node.id,
                                 pin.id, field_path + ".schema_id",
                                 "Reference the canonical schema for this data contract.");
            }
            if (pin.contract_version == 0) {
                result.add_error("OO-COMPILER-PIN-002",
                                 "data pin contract_version must be greater than zero", node.id,
                                 pin.id, field_path + ".contract_version",
                                 "Use the schema contract version declared by M02.");
            }
            if (pin.type_id.empty()) {
                result.add_error("OO-COMPILER-PIN-003", "data pin type_id is required", node.id,
                                 pin.id, field_path + ".type_id",
                                 "Map the Graph pin to a registered M04 PinType id.");
            }
        };
        for (std::size_t i = 0; i < node.inputs.size(); ++i) {
            validate_pin(node.inputs[i], "nodes[" + std::to_string(node_index) + "].inputs[" +
                                             std::to_string(i) + "]");
        }
        for (std::size_t i = 0; i < node.outputs.size(); ++i) {
            validate_pin(node.outputs[i], "nodes[" + std::to_string(node_index) + "].outputs[" +
                                              std::to_string(i) + "]");
        }
    }
}

void validate_control_specs(const Graph& graph, CompileResult& result) {
    for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
        const auto& node = graph.nodes[i];
        const auto& control = node.control;
        if (control.empty()) continue;
        const auto base = "nodes[" + std::to_string(i) + "].control";

        if (graph.execution_model == blueprint::GraphExecutionModel::kHybridToken &&
            (control.kind == ControlNodeKind::kIf || control.kind == ControlNodeKind::kWhile)) {
            const auto condition_id = control.condition_pin_id.empty() ? std::string("condition")
                                                                       : control.condition_pin_id;
            const auto condition =
                std::find_if(node.inputs.begin(), node.inputs.end(), [&](const Pin& pin) {
                    return pin.id == condition_id && pin.kind == PinKind::kData &&
                           pin.type_id == "bool";
                });
            if (condition == node.inputs.end()) {
                result.add_error("OO-COMPILER-HYBRID-014",
                                 "branch or while condition must be a declared boolean data input",
                                 node.id, condition_id, base + ".condition_pin_id",
                                 "Declare a bool input and bind the condition explicitly.");
            }
        }
        if (control.kind == ControlNodeKind::kPhi) {
            const auto input_count =
                std::count_if(node.inputs.begin(), node.inputs.end(),
                              [](const Pin& pin) { return pin.kind == PinKind::kData; });
            const auto output_count =
                std::count_if(node.outputs.begin(), node.outputs.end(),
                              [](const Pin& pin) { return pin.kind == PinKind::kData; });
            if (input_count < 2 || output_count != 1)
                result.add_error(
                    "OO-COMPILER-HYBRID-015",
                    "Phi requires at least two data inputs and exactly one data output", node.id,
                    {}, "nodes." + node.id + ".pins",
                    "Declare branch inputs and one typed merged output.");
        }
        if (control.version == 0) {
            result.add_error("OO-COMPILER-CONTROL-001",
                             "control spec version must be greater than zero", node.id, {},
                             base + ".version",
                             "Use a positive version so control semantics can be migrated.");
        }
        if (control.kind == ControlNodeKind::kUnknown) {
            result.add_error("OO-COMPILER-CONTROL-004", "control kind is not recognized", node.id,
                             {}, base + ".kind",
                             "Use none, if, foreach, while, subworkflow, or optimizer.");
        }
        if ((control.kind == ControlNodeKind::kForEach || control.kind == ControlNodeKind::kWhile ||
             control.kind == ControlNodeKind::kOptimizer) &&
            control.max_iterations == 0 && control.max_elapsed_ms == 0) {
            result.add_error(
                "OO-COMPILER-CONTROL-002", "loop-like control node requires a finite stop guard",
                node.id, {}, base,
                "Set max_iterations or max_elapsed_ms to prevent unbounded execution.");
        }
        if (control.kind == ControlNodeKind::kSubWorkflow && control.subworkflow_id.empty()) {
            result.add_error("OO-COMPILER-CONTROL-003",
                             "subworkflow control node requires subworkflow_id", node.id, {},
                             base + ".subworkflow_id",
                             "Reference a stable compiled subworkflow id.");
        }
    }
}

void validate_external_inputs(const Graph& graph, CompileResult& result) {
    for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
        const auto& node = graph.nodes[i];
        const auto mode = node.input_mode;
        if (!is_external_input_mode(mode)) continue;

        if (node.adapter_id.empty()) {
            result.add_error(
                "OO-COMPILER-ADAPTER-001", "external input node requires adapter_id", node.id, {},
                "nodes[" + std::to_string(i) + "].adapter_id",
                "Route offline, replay, TCP, or UDP inputs through a declared adapter.");
        }
        if (requires_mapping(mode) && node.dataset_mapping_id.empty()) {
            result.add_error("OO-COMPILER-ADAPTER-002",
                             "file or replay input requires dataset_mapping_id", node.id, {},
                             "nodes[" + std::to_string(i) + "].dataset_mapping_id",
                             "Declare the mapping that translates the source dataset into the "
                             "canonical contract.");
        }
    }
}

void validate_streaming_edges(const Graph& graph, CompileResult& result) {
    for (const auto& edge : graph.edges) {
        const auto* source = graph.find_node(edge.from_node_id);
        const auto* target = graph.find_node(edge.to_node_id);
        if (source == nullptr || target == nullptr) continue;
        const auto mode = source->input_mode;
        if (!is_live_input_mode(mode)) continue;

        const auto source_streaming = source->streaming_mode;
        if (!can_output_stream(source_streaming)) {
            result.add_error(
                "OO-COMPILER-STREAM-001", "live input source does not declare output streaming",
                source->id, edge.from_pin_id, "nodes." + source->id + ".streaming_mode",
                "Set streaming_mode to output or bidirectional for TCP/UDP/live sources.");
        }
        const auto target_streaming = target->streaming_mode;
        if (!can_input_stream(target_streaming)) {
            result.add_error(
                "OO-COMPILER-STREAM-002", "live stream target does not accept streaming input",
                target->id, edge.to_pin_id, "nodes." + target->id + ".streaming_mode",
                "Set streaming_mode to input or bidirectional, or insert a buffering adapter.");
        }
    }
}

void validate_type_edges(const Graph& graph, const types::TypeRegistry& registry,
                         const CompileOptions& options, CompileResult& result) {
    if (options.require_registered_pin_types) {
        for (const auto& node : graph.nodes) {
            const auto validate_pins = [&](const auto& pins, std::string_view direction) {
                for (const auto& pin : pins) {
                    if (pin.kind != PinKind::kData || registry.find_type(pin.type_id) != nullptr)
                        continue;
                    result.add_error(
                        "OO-COMPILER-TYPE-001", "data pin type is not registered", node.id,
                        pin.id, "nodes." + node.id + "." + std::string(direction) + "." + pin.id,
                        "Install the declaring package or register its canonical PinType.");
                }
            };
            validate_pins(node.inputs, "inputs");
            validate_pins(node.outputs, "outputs");
        }
    }
    for (const auto& edge : graph.edges) {
        if (edge.kind != EdgeKind::kData) continue;
        const bool has_option_binding =
            std::any_of(options.field_bindings.begin(), options.field_bindings.end(),
                        [&](const auto& binding) { return binding.edge_id == edge.id; });
        if (!edge.field_bindings.empty() || has_option_binding) {
            continue;
        }
        const auto* from_pin = graph.find_pin(edge.from_node_id, edge.from_pin_id);
        const auto* to_pin = graph.find_pin(edge.to_node_id, edge.to_pin_id);
        if (from_pin == nullptr || to_pin == nullptr) continue;

        if (!options.require_registered_pin_types) continue;

        types::TypeCheckContext context{
            .from_node_id = edge.from_node_id,
            .from_pin_id = edge.from_pin_id,
            .to_node_id = edge.to_node_id,
            .to_pin_id = edge.to_pin_id,
            .adapter_id = to_pin->adapter_id,
        };
        auto type_result = registry.check_connection(from_pin->type_id, to_pin->type_id, context);
        if (!type_result.ok()) {
            append_diagnostics(result, std::move(type_result.diagnostics), edge);
            continue;
        }
    }
}

[[nodiscard]] const contracts::PayloadSchema* find_payload_schema(
    const CompileOptions& options, std::string_view schema_id) noexcept {
    for (const auto& schema : options.payload_schemas) {
        if (schema.schema_id == schema_id) return &schema;
    }
    return nullptr;
}

[[nodiscard]] std::vector<contracts::FieldBinding> field_bindings_for_edge(
    const CompileOptions& options, std::string_view edge_id) {
    std::vector<contracts::FieldBinding> bindings;
    for (const auto& spec : options.field_bindings) {
        if (spec.edge_id == edge_id) bindings.push_back(spec.binding);
    }
    return bindings;
}

[[nodiscard]] std::vector<contracts::FieldBinding> effective_field_bindings_for_edge(
    const Edge& edge, const std::vector<contracts::FieldBinding>& option_bindings) {
    if (!edge.field_bindings.empty()) return edge.field_bindings;
    return option_bindings;
}

void add_connection_error(CompileResult& result, const Edge& edge, std::string code,
                          std::string message, std::string field_path, std::string suggestion) {
    result.add_error(std::move(code), std::move(message), edge.to_node_id, edge.to_pin_id,
                     std::move(field_path), std::move(suggestion));
}

[[nodiscard]] bool validate_payload_schema_catalog(const CompileOptions& options,
                                                   CompileResult& result) {
    bool ok = true;
    std::unordered_set<std::string> seen;
    for (const auto& schema : options.payload_schemas) {
        auto validation = schema.validate();
        if (!validation.ok()) {
            ok = false;
            for (auto diagnostic : validation.diagnostics) {
                if (diagnostic.field_path.empty()) diagnostic.field_path = "payload_schemas";
                result.diagnostics.push_back(std::move(diagnostic));
            }
        }
        if (!schema.schema_id.empty() && !seen.insert(schema.schema_id).second) {
            ok = false;
            result.add_error("OO-COMPILER-CONTRACT-002",
                             "duplicate payload schema id in compile options", {}, {},
                             "payload_schemas." + schema.schema_id,
                             "Provide each payload schema id only once.");
        }
    }
    return ok;
}

[[nodiscard]] contracts::AdapterRegistry build_adapter_registry(const CompileOptions& options,
                                                                CompileResult& result) {
    contracts::AdapterRegistry registry;
    for (const auto& adapter : options.adapters) {
        auto validation = registry.register_adapter(adapter);
        if (!validation.ok()) {
            for (auto diagnostic : validation.diagnostics) {
                if (diagnostic.field_path.empty()) diagnostic.field_path = "adapters";
                result.diagnostics.push_back(std::move(diagnostic));
            }
        }
    }
    return registry;
}

[[nodiscard]] bool validate_mapping_bindings(const Edge& edge,
                                             const contracts::PayloadSchema& target_schema,
                                             const std::vector<contracts::FieldBinding>& bindings,
                                             CompileResult& result) {
    bool ok = true;
    std::set<core::FieldPath> targets;
    for (const auto& binding : bindings) {
        if (binding.source.type != contracts::BindingSourceType::kUpstreamField &&
            binding.source.type != contracts::BindingSourceType::kFixedValue) {
            ok = false;
            add_connection_error(result, edge, "OO-COMPILER-MAPPING-002",
                                 "field binding source is not supported by the current Runtime",
                                 "field_bindings." + binding.target_field + ".source.type",
                                 "Use upstream_field or fixed_value; graph/runtime parameters "
                                 "remain authoring-only in this release.");
            continue;
        }
        if (binding.source.type == contracts::BindingSourceType::kUpstreamField &&
            binding.source.node_id != edge.from_node_id) {
            ok = false;
            add_connection_error(result, edge, "OO-COMPILER-MAPPING-003",
                                 "field binding source must be the connected upstream node",
                                 "field_bindings." + binding.target_field + ".source.node_id",
                                 "Connect the intended producer with an explicit edge and bind its "
                                 "declared output.");
        }
        auto validation = binding.validate(target_schema);
        if (!validation.ok()) {
            ok = false;
            append_contract_diagnostics(result, validation, edge);
        }
        if (!binding.target_path || !targets.insert(*binding.target_path).second) {
            ok = false;
            add_connection_error(result, edge, "OO-COMPILER-CONTRACT-004",
                                 "field binding target is duplicated on the same edge",
                                 "field_bindings." + binding.target_field,
                                 "Bind each downstream required field once.");
        }
    }

    return ok;
}

[[nodiscard]] bool json_path_exists(const nlohmann::json& object, std::string_view path) {
    if (!object.is_object() || path.empty()) return false;
    const nlohmann::json* cursor = &object;
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto end = path.find('.', start);
        const auto part = std::string(
            path.substr(start, end == std::string_view::npos ? path.size() - start : end - start));
        if (part.empty() || !cursor->is_object()) return false;
        const auto it = cursor->find(part);
        if (it == cursor->end()) return false;
        if (end == std::string_view::npos) return true;
        cursor = &(*it);
        start = end + 1U;
    }
    return false;
}

void validate_required_payload_fields(const Graph& graph, const CompileOptions& options,
                                      const ConnectionMap& connections,
                                      const std::map<std::string, nlohmann::json>* node_payloads,
                                      CompileResult& result, bool require_complete_inputs = true) {
    std::set<contracts::Endpoint> whole_pin_inputs;
    std::map<std::pair<contracts::Endpoint, core::FieldPath>, std::string> bound_fields;

    for (const auto& edge : graph.edges) {
        if (edge.kind != EdgeKind::kData) continue;
        const auto connection_it = connections.find(edge.id);
        if (connection_it == connections.end()) continue;
        const auto pin_key = contracts::Endpoint{contracts::NodeId(edge.to_node_id),
                                                 contracts::PinId(edge.to_pin_id)};
        const auto& connection = connection_it->second;
        if (connection.resolution == PlanConnectionResolution::kDirectBinding ||
            connection.resolution == PlanConnectionResolution::kAdapter) {
            whole_pin_inputs.insert(pin_key);
            continue;
        }
        if (connection.resolution != PlanConnectionResolution::kDeclarativeMapping) continue;
        for (const auto& binding : connection.field_bindings) {
            const auto field_key = std::make_pair(pin_key, binding.target_path.value());
            if (binding.target_path->empty()) whole_pin_inputs.insert(pin_key);
            const auto [existing, inserted] = bound_fields.emplace(field_key, edge.id);
            if (!inserted) {
                add_connection_error(result, edge, "OO-COMPILER-CONTRACT-004",
                                     "required target payload field is bound by multiple edges",
                                     "field_bindings." + binding.target_field,
                                     "Keep exactly one source for each downstream payload field; "
                                     "first binding is on edge '" +
                                         existing->second + "'.");
            }
        }
    }

    if (!require_complete_inputs) return;
    for (const auto& node : graph.nodes) {
        const nlohmann::json* payload = nullptr;
        if (node_payloads != nullptr) {
            const auto payload_it = node_payloads->find(node.id);
            if (payload_it != node_payloads->end()) payload = &payload_it->second;
        }
        for (const auto& pin : node.inputs) {
            if (pin.kind != PinKind::kData) continue;
            const auto* schema = find_payload_schema(options, pin.schema_id);
            if (schema == nullptr) continue;
            const auto pin_key =
                contracts::Endpoint{contracts::NodeId(node.id), contracts::PinId(pin.id)};
            const bool whole_value_supplied = whole_pin_inputs.contains(pin_key);
            for (const auto& field : schema->fields) {
                auto default_value = field.resolved_default();
                if (!default_value.ok()) {
                    result.add_error("OO-COMPILER-CONTRACT-DEFAULT",
                                     default_value.status().message(), node.id, pin.id,
                                     "fields.default", "Declare one valid typed default value.");
                    continue;
                }
                if (!field.required || whole_value_supplied || default_value.value().has_value())
                    continue;
                if (payload != nullptr && (field.path ? field.path->read(*payload).ok()
                                                      : json_path_exists(*payload, field.id)))
                    continue;
                if (bound_fields.contains(
                        {pin_key,
                         (field.path ? *field.path
                                     : core::FieldPath::parse_legacy_dot(field.id).value())}))
                    continue;
                result.add_error("OO-COMPILER-CONTRACT-004",
                                 "required target payload field is not supplied", node.id, pin.id,
                                 "field_bindings." + field.id,
                                 "Provide the field through BlueprintDocument payload, a field "
                                 "binding, a schema default, or an adapter.");
            }
        }
    }
}

[[nodiscard]] CompileConnectionResult connection_result_for_edge(const Edge& edge) {
    CompileConnectionResult connection;
    connection.edge_id = edge.id;
    connection.from_node_id = edge.from_node_id;
    connection.from_pin_id = edge.from_pin_id;
    connection.to_node_id = edge.to_node_id;
    connection.to_pin_id = edge.to_pin_id;
    connection.resolution = PlanConnectionResolution::kRejected;
    return connection;
}

[[nodiscard]] ConnectionMap validate_payload_connections(
    const Graph& graph, const CompileOptions& options,
    const std::map<std::string, nlohmann::json>* node_payloads, CompileResult& result,
    bool require_complete_inputs = true) {
    ConnectionMap connections;
    const bool catalog_ok = validate_payload_schema_catalog(options, result);
    auto adapter_registry = build_adapter_registry(options, result);
    if (!catalog_ok) return connections;

    for (const auto& edge : graph.edges) {
        if (edge.kind != EdgeKind::kData) continue;
        auto connection_result = connection_result_for_edge(edge);

        const auto* source_pin = graph.find_pin(edge.from_node_id, edge.from_pin_id);
        const auto* target_pin = graph.find_pin(edge.to_node_id, edge.to_pin_id);
        if (source_pin == nullptr || target_pin == nullptr) {
            result.connections.push_back(std::move(connection_result));
            continue;
        }

        const auto* source_schema = find_payload_schema(options, source_pin->schema_id);
        const auto* target_schema = find_payload_schema(options, target_pin->schema_id);
        if (source_schema == nullptr || target_schema == nullptr) {
            if (source_schema == nullptr) {
                add_connection_error(
                    result, edge, "OO-COMPILER-CONTRACT-003",
                    "source payload schema is not registered", "source.schema_id",
                    "Register the upstream PayloadSchema before compiling strict M13 contracts.");
            }
            if (target_schema == nullptr) {
                add_connection_error(
                    result, edge, "OO-COMPILER-CONTRACT-003",
                    "target payload schema is not registered", "target.schema_id",
                    "Register the downstream PayloadSchema before compiling strict M13 contracts.");
            }
            result.connections.push_back(std::move(connection_result));
            continue;
        }

        PlanConnectionContract connection;
        connection.upstream_schema_id = source_schema->schema_id;
        connection.upstream_schema_version = source_schema->schema_version;
        connection.downstream_schema_id = target_schema->schema_id;
        connection.downstream_schema_version = target_schema->schema_version;

        auto option_bindings = field_bindings_for_edge(options, edge.id);
        if (!edge.field_bindings.empty() && !option_bindings.empty()) {
            add_connection_error(
                result, edge, "OO-COMPILER-MAPPING-001",
                "field bindings are declared both on Blueprint edge and CompileOptions",
                "edges." + edge.id + ".field_bindings",
                "Keep mapping in the Blueprint edge for editor-authored graphs, or remove the "
                "CompileOptions fallback.");
            result.connections.push_back(std::move(connection_result));
            continue;
        }

        auto bindings = effective_field_bindings_for_edge(edge, option_bindings);
        if (!bindings.empty()) {
            bool paths_valid = true;
            for (auto& binding : bindings) {
                const auto prepared =
                    contracts::prepare_binding_paths(binding, source_schema, target_schema);
                if (!prepared.ok()) {
                    add_connection_error(
                        result, edge, "OO-COMPILER-MAPPING-PATH", prepared.message(),
                        "field_bindings",
                        "Declare a schema-resolved field path or explicit segments.");
                    paths_valid = false;
                }
            }
            if (!paths_valid ||
                !validate_mapping_bindings(edge, *target_schema, bindings, result)) {
                result.connections.push_back(std::move(connection_result));
                continue;
            }
            connection.resolution = PlanConnectionResolution::kDeclarativeMapping;
            connection.field_bindings = std::move(bindings);
            connection_result.resolution = PlanConnectionResolution::kDeclarativeMapping;
            connections.emplace(edge.id, std::move(connection));
            result.connections.push_back(std::move(connection_result));
            continue;
        }

        if (source_schema->schema_id == target_schema->schema_id) {
            connection.resolution = PlanConnectionResolution::kDirectBinding;
            connection_result.resolution = PlanConnectionResolution::kDirectBinding;
            connections.emplace(edge.id, std::move(connection));
            result.connections.push_back(std::move(connection_result));
            continue;
        }

        auto dry_run =
            contracts::dry_run_connection(source_schema->schema_id, target_schema->schema_id,
                                          adapter_registry, options.lossy_adapter_confirmed);
        if (dry_run.status == contracts::ContractDryRunStatus::kAdapterAvailable &&
            dry_run.adapter != nullptr) {
            connection.resolution = PlanConnectionResolution::kAdapter;
            connection.adapter_id = dry_run.adapter->adapter_id;
            connection.adapter_version = dry_run.adapter->version;
            connection.adapter_lossy = dry_run.adapter->lossy;
            connection.adapter_requires_confirmation = dry_run.adapter->requires_confirmation;
            connection_result.resolution = PlanConnectionResolution::kAdapter;
            connection_result.adapter_id = dry_run.adapter->adapter_id;
            connections.emplace(edge.id, std::move(connection));
            result.connections.push_back(std::move(connection_result));
            continue;
        }

        if (dry_run.status == contracts::ContractDryRunStatus::kLossyNeedsConfirmation) {
            add_connection_error(
                result, edge, "OO-COMPILER-CONTRACT-006",
                "lossy adapter requires explicit confirmation", "adapters.lossy",
                "Confirm this lossy conversion in the graph or choose a non-lossy adapter.");
            result.connections.push_back(std::move(connection_result));
            continue;
        }

        add_connection_error(
            result, edge, "OO-COMPILER-CONTRACT-005",
            "no direct binding, declarative mapping, or registered adapter is available",
            "edges." + edge.id,
            "Add field bindings, register an adapter, or connect compatible payload schemas.");
        if (!dry_run.validation.ok()) append_contract_diagnostics(result, dry_run.validation, edge);
        result.connections.push_back(std::move(connection_result));
    }
    validate_required_payload_fields(graph, options, connections, node_payloads, result,
                                     require_complete_inputs);
    return connections;
}

[[nodiscard]] ExecutionPlan build_plan(const Graph& graph, const std::vector<std::string>& order,
                                       const CompileOptions& options,
                                       const ConnectionMap& connections,
                                       CompiledControlFlow control_flow) {
    ExecutionPlan plan;
    plan.id = options.plan_id_prefix.empty() ? graph.id + ".plan.v0"
                                             : options.plan_id_prefix + "." + graph.id;
    plan.graph_id = graph.id;
    plan.execution_model = graph.execution_model;
    plan.version = graph.execution_model == blueprint::GraphExecutionModel::kHybridToken
                       ? (control_flow.parallel_groups.empty() ? 5U : 6U)
                       : 0U;
    plan.context_schema_version =
        graph.execution_model == blueprint::GraphExecutionModel::kHybridToken ? 1U : 0U;
    plan.control_flow = std::move(control_flow);
    plan.control_policy = graph.control_policy;
    plan.topological_order = order;

    for (const auto& node_id : order) {
        const auto* node = graph.find_node(node_id);
        if (node != nullptr) {
            auto compiled = plan_node_from_node(*node);
            auto lock_pins = [&](auto& pins) {
                for (auto& pin : pins) {
                    const auto* schema = find_payload_schema(options, pin.schema_id);
                    if (schema != nullptr && !schema->contract_package_closure.empty())
                        pin.contract_schema_json = schema->to_json();
                }
            };
            lock_pins(compiled.inputs);
            lock_pins(compiled.outputs);
            plan.nodes.push_back(std::move(compiled));
        }
    }
    for (const auto& edge : graph.edges) {
        const auto* source_pin = graph.find_pin(edge.from_node_id, edge.from_pin_id);
        const auto* target_pin = graph.find_pin(edge.to_node_id, edge.to_pin_id);
        if (source_pin != nullptr && target_pin != nullptr) {
            plan.edges.push_back(plan_edge_from_edge(edge, *source_pin, *target_pin, connections));
        }
    }
    return plan;
}

}  // namespace

bool CompileResult::ok() const noexcept {
    if (!plan.has_value()) return false;
    return std::none_of(diagnostics.begin(), diagnostics.end(), is_error);
}

void CompileResult::add_error(std::string code, std::string message, std::string node_id,
                              std::string pin_id, std::string field_path, std::string suggestion) {
    auto diagnostic = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    diagnostic.node_id = std::move(node_id);
    diagnostic.pin_id = std::move(pin_id);
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    diagnostics.push_back(std::move(diagnostic));
}

GraphCompiler::GraphCompiler(types::TypeRegistry registry) : registry_(std::move(registry)) {}

const types::TypeRegistry& GraphCompiler::type_registry() const noexcept { return registry_; }

void GraphCompiler::set_type_registry(types::TypeRegistry registry) {
    registry_ = std::move(registry);
}

std::vector<diagnostics::Diagnostic> GraphCompiler::validate_edit(
    const blueprint::Graph& input, const CompileOptions& options) const try {
    Graph graph(input, options);
    CompileResult result;
    auto structural = graph.validate();
    if (!structural.ok()) return std::move(structural.diagnostics);
    validate_pin_contracts(graph, result);
    validate_type_edges(graph, registry_, options, result);
    if (options.enforce_streaming_contracts) validate_streaming_edges(graph, result);
    if (options.enforce_payload_contracts)
        (void)validate_payload_connections(graph, options, nullptr, result, false);
    return std::move(result.diagnostics);
} catch (const detail::AnalysisLimit& error) {
    return {diagnostics::Diagnostic::error("OO-COMPILER-BUDGET", error.what())};
}

CompileResult GraphCompiler::compile(const blueprint::Graph& graph,
                                     const CompileOptions& options) const {
    return compile_graph(graph, options, nullptr);
}

CompileResult GraphCompiler::compile_graph(
    const blueprint::Graph& input, const CompileOptions& options,
    const std::map<std::string, nlohmann::json>* node_payloads) const try {
    Graph graph(input, options);
    CompileResult result;

    auto graph_validation = graph.validate();
    for (auto& diagnostic : graph_validation.diagnostics) {
        result.diagnostics.push_back(std::move(diagnostic));
    }
    if (!graph_validation.ok()) return result;

    if (graph.nodes.empty()) {
        result.add_error("OO-COMPILER-GRAPH-001", "graph must contain at least one node", {}, {},
                         "nodes", "Add at least one executable node before compiling.");
        return result;
    }

    validate_pin_contracts(graph, result);
    validate_control_specs(graph, result);
    if (options.require_external_input_adapters) validate_external_inputs(graph, result);
    if (options.enforce_streaming_contracts) validate_streaming_edges(graph, result);
    validate_type_edges(graph, registry_, options, result);
    ConnectionMap payload_connections;
    if (options.enforce_payload_contracts) {
        payload_connections = validate_payload_connections(graph, options, node_payloads, result);
    }

    auto control_flow = compile_control_flow(graph, result);
    auto order = topological_sort(
        graph, result, graph.execution_model == blueprint::GraphExecutionModel::kHybridToken);
    if (std::any_of(result.diagnostics.begin(), result.diagnostics.end(), is_error)) return result;

    try {
        result.plan =
            build_plan(graph, order, options, payload_connections, std::move(control_flow));
    } catch (const std::invalid_argument& error) {
        result.add_error("OO-COMPILER-MAPPING-PATH", error.what(), {}, {}, "field_bindings",
                         "Use explicit segments or a valid legacy field path.");
    }
    graph.check();
    return result;
} catch (const detail::AnalysisLimit& error) {
    CompileResult result;
    result.add_error(
        "OO-COMPILER-BUDGET", error.what(), {}, {}, "performance_policy",
        "Adjust declared compile policy or simplify the graph; no nodes were executed.");
    return result;
}

CompileResult GraphCompiler::compile(const blueprint::BlueprintDocument& document,
                                     const CompileOptions& options) const try {
    Graph indexed(document.graph, options);
    auto document_status = document.validate();
    if (!document_status.ok()) {
        CompileResult result;
        result.add_error("OO-COMPILER-DOCUMENT-001", document_status.message(),
                         document_status.node_id(), document_status.pin_id(),
                         document_status.field_path(), document_status.suggestion());
        return result;
    }
    auto actual_digest = document.compute_content_digest();
    if (actual_digest.is_error() || actual_digest.value() != document.content_digest) {
        CompileResult result;
        result.add_error("OO-COMPILER-DOCUMENT-002",
                         actual_digest.is_error() ? actual_digest.status().message()
                                                  : "Blueprint document content digest is stale",
                         {}, {}, "content_digest",
                         "Refresh or re-import the Blueprint document before compiling.");
        return result;
    }

    CompileResult simulation_validation;
    const auto& sim_spec = document.simulation;
    bool has_fixed_step = false;
    for (const auto& node : document.graph.nodes) {
        const auto execution_status = node.execution.validate();
        if (!execution_status.ok()) {
            simulation_validation.add_error(
                "OO-COMPILER-SIMULATION-001", execution_status.message(), node.id, {},
                execution_status.field_path(), execution_status.suggestion());
            continue;
        }
        if (!sim_spec.enabled && node.execution.mode != simulation::NodeExecutionMode::kBatch) {
            simulation_validation.add_error(
                "OO-COMPILER-SIMULATION-002",
                "scheduled node requires Blueprint simulation to be enabled", node.id, {},
                "execution.mode", "Enable simulation or use batch execution mode.");
            continue;
        }
        if (node.execution.mode == simulation::NodeExecutionMode::kBatch) continue;
        const auto* domain = sim_spec.find_time_domain(node.execution.time_domain_id);
        if (domain == nullptr) {
            simulation_validation.add_error(
                "OO-COMPILER-SIMULATION-003", "node references an unknown time domain", node.id, {},
                "execution.time_domain_id",
                "Declare the referenced time domain in BlueprintDocument.simulation.");
            continue;
        }
        if (node.execution.mode == simulation::NodeExecutionMode::kFixedStep) {
            has_fixed_step = true;
            if (domain->mode != simulation::TimeDomainMode::kFixedStep) {
                simulation_validation.add_error(
                    "OO-COMPILER-SIMULATION-004",
                    "fixed-step node must reference a fixed-step time domain", node.id, {},
                    "execution.time_domain_id",
                    "Use a fixed_step time domain with a positive step.");
            }
        } else if (domain->mode != simulation::TimeDomainMode::kDiscreteEvent) {
            simulation_validation.add_error(
                "OO-COMPILER-SIMULATION-005",
                "event-driven node must reference a discrete-event time domain", node.id, {},
                "execution.time_domain_id", "Use a discrete_event time domain.");
        }
    }
    for (const auto& edge : document.graph.edges) {
        const auto* source = indexed.find_node(edge.from_node_id);
        const auto* target = indexed.find_node(edge.to_node_id);
        if (source != nullptr && target != nullptr &&
            source->execution.mode != simulation::NodeExecutionMode::kBatch &&
            target->execution.mode == simulation::NodeExecutionMode::kBatch) {
            simulation_validation.add_error("OO-COMPILER-SIMULATION-007",
                                            "scheduled node cannot feed a batch-only node",
                                            target->id, edge.to_pin_id, "edges." + edge.id,
                                            "Move the target into a simulation time domain or add "
                                            "an explicit batch boundary adapter.");
        }
    }
    if (has_fixed_step && !sim_spec.limits.end_time_ns.has_value() &&
        !sim_spec.limits.max_steps.has_value()) {
        simulation_validation.add_error(
            "OO-COMPILER-SIMULATION-006", "fixed-step simulation requires an explicit horizon", {},
            {}, "simulation.limits",
            "Set end_time_ns or max_steps before compiling the simulation.");
    }
    if (!simulation_validation.diagnostics.empty()) return simulation_validation;

    auto result = compile_graph(document.graph, options, &document.node_payloads);
    if (!result.plan.has_value()) return result;
    const bool hybrid =
        document.graph.execution_model == blueprint::GraphExecutionModel::kHybridToken;
    result.plan->version = hybrid ? 5U : 2U;
    result.plan->context_schema_version = hybrid ? 1U : 0U;
    if (hybrid && !result.plan->control_flow.parallel_groups.empty()) result.plan->version = 6U;
    result.plan->id = options.plan_id_prefix.empty()
                          ? document.graph.id + (hybrid ? (result.plan->version == 6U ? ".plan.v6" : ".plan.v5") : ".plan.v2")
                          : options.plan_id_prefix + "." + document.graph.id;
    result.plan->simulation = document.simulation;
    auto execution_digest = document.compute_execution_digest();
    if (execution_digest.is_error()) {
        result.add_error("OO-COMPILER-DOCUMENT-004", execution_digest.status().message(), {}, {},
                         "execution_digest",
                         "Fix the executable Blueprint semantics before compiling.");
        result.plan.reset();
        return result;
    }
    result.plan->blueprint_authoring_digest = document.content_digest;
    result.plan->blueprint_digest = std::move(execution_digest).value();
    result.plan->blueprint_revision = document.revision;
    for (auto& node : result.plan->nodes) {
        auto digest = document.node_configuration_digest(node.node_id);
        if (digest.is_error()) {
            result.add_error("OO-COMPILER-DOCUMENT-003", digest.status().message(), node.node_id,
                             {}, digest.status().field_path(), digest.status().suggestion());
            result.plan.reset();
            return result;
        }
        node.configuration_digest = std::move(digest).value();
    }
    indexed.check();
    return result;
} catch (const detail::AnalysisLimit& error) {
    CompileResult result;
    result.add_error("OO-COMPILER-BUDGET", error.what());
    return result;
}

std::vector<diagnostics::Diagnostic> detail::validate_control_data(const blueprint::Graph& graph,
                                                                   const std::string& entry) try {
    CompileResult result;
    validate_control_data_availability(graph, entry, result);
    return std::move(result.diagnostics);
} catch (const detail::AnalysisLimit& error) {
    return {diagnostics::Diagnostic::error("OO-COMPILER-BUDGET", error.what())};
}

}  // namespace compiler
}  // namespace openocean
