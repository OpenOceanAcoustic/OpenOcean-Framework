#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <string>

#include "openocean/compiler/execution_plan_validator.hpp"
#include "openocean/compiler/graph_compiler.hpp"

using namespace openocean::blueprint;
using namespace openocean::compiler;

namespace {

Pin exec_pin(std::string id, PinDirection direction) {
    Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = direction;
    pin.kind = PinKind::kExec;
    return pin;
}

Pin outcome_pin(std::string id, ExecOutcomeClass outcome_class, bool terminal_allowed = false) {
    auto pin = exec_pin(id, PinDirection::kOutput);
    pin.exec.outcome_id = id;
    pin.exec.outcome_class = outcome_class;
    pin.exec.terminal_allowed = terminal_allowed;
    return pin;
}

Pin data_pin(std::string id, PinDirection direction, std::string type = "json") {
    Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = direction;
    pin.kind = PinKind::kData;
    pin.schema_id = "openocean.test.value.v1";
    pin.type_id = std::move(type);
    return pin;
}

Node flow_node(std::string id, ControlNodeKind kind) {
    Node node;
    node.id = std::move(id);
    node.manifest_node_id = "Flow." + std::string(to_string(kind));
    node.display_name = node.manifest_node_id;
    node.plugin_id = "openocean.flow";
    node.control.kind = kind;
    node.activation_mode = NodeActivationMode::kExecAction;
    return node;
}

Node action_node(std::string id) {
    Node node;
    node.id = std::move(id);
    node.manifest_node_id = "Test.Action";
    node.display_name = node.manifest_node_id;
    node.plugin_id = "openocean.test";
    node.activation_mode = NodeActivationMode::kExecAction;
    node.inputs.push_back(exec_pin("in", PinDirection::kInput));
    node.outputs = {
        outcome_pin("done", ExecOutcomeClass::kSuccess, true),
        outcome_pin("failed", ExecOutcomeClass::kFailure),
    };
    return node;
}

Edge exec_edge(std::string id, std::string from_node, std::string from_pin, std::string to_node,
               std::string to_pin) {
    Edge edge;
    edge.id = std::move(id);
    edge.from_node_id = std::move(from_node);
    edge.from_pin_id = std::move(from_pin);
    edge.to_node_id = std::move(to_node);
    edge.to_pin_id = std::move(to_pin);
    edge.kind = EdgeKind::kExec;
    return edge;
}

CompileOptions relaxed_options() {
    CompileOptions options;
    options.require_registered_pin_types = false;
    options.require_external_input_adapters = false;
    options.enforce_streaming_contracts = false;
    options.enforce_payload_contracts = false;
    return options;
}

Graph simple_hybrid_graph() {
    Graph graph;
    graph.id = "hybrid.simple";
    graph.execution_model = GraphExecutionModel::kHybridToken;

    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out", PinDirection::kOutput));
    auto action = action_node("action");
    auto done = flow_node("return", ControlNodeKind::kReturn);
    done.inputs.push_back(exec_pin("in", PinDirection::kInput));

    graph.nodes = {entry, action, done};
    graph.edges = {
        exec_edge("entry-action", "entry", "out", "action", "in"),
        exec_edge("action-return", "action", "done", "return", "in"),
    };
    return graph;
}

}  // namespace

TEST_CASE("Blueprint graph persists explicit execution model and activation mode",
          "[compiler][hybrid]") {
    auto graph = simple_hybrid_graph();
    const auto restored = Graph::from_json(graph.to_json());
    REQUIRE(restored == graph);
    REQUIRE(restored.execution_model == GraphExecutionModel::kHybridToken);
    REQUIRE(restored.find_node("action")->activation_mode == NodeActivationMode::kExecAction);

    Graph legacy;
    legacy.id = "legacy";
    const auto migrated = Graph::from_json(legacy.to_json());
    REQUIRE(migrated.execution_model == GraphExecutionModel::kDataflow);
}

TEST_CASE("GraphCompiler emits ExecutionPlan v5 control successors", "[compiler][hybrid]") {
    GraphCompiler compiler;
    const auto result = compiler.compile(simple_hybrid_graph(), relaxed_options());
    REQUIRE(result.ok());
    REQUIRE(result.plan->version == 5);
    REQUIRE(result.plan->execution_model == GraphExecutionModel::kHybridToken);
    REQUIRE(result.plan->context_schema_version == 1);
    REQUIRE(result.plan->control_flow.entry_node_id == "entry");
    REQUIRE(result.plan->control_flow.successors.size() == 2);
}

TEST_CASE("GraphCompiler pairs structured parallel branches into ExecutionPlan v6",
          "[compiler][hybrid][parallel]") {
    Graph graph;
    graph.id = "hybrid.parallel";
    graph.execution_model = GraphExecutionModel::kHybridToken;
    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out", PinDirection::kOutput));
    auto fork = flow_node("fork", ControlNodeKind::kParallelFork);
    fork.inputs.push_back(exec_pin("in", PinDirection::kInput));
    fork.outputs = {exec_pin("branch_a", PinDirection::kOutput),
                    exec_pin("branch_b", PinDirection::kOutput)};
    auto branch_a = flow_node("a", ControlNodeKind::kSequence);
    branch_a.inputs.push_back(exec_pin("in", PinDirection::kInput));
    branch_a.outputs.push_back(exec_pin("out", PinDirection::kOutput));
    auto branch_b = flow_node("b", ControlNodeKind::kSequence);
    branch_b.inputs.push_back(exec_pin("in", PinDirection::kInput));
    branch_b.outputs.push_back(exec_pin("out", PinDirection::kOutput));
    auto join = flow_node("join", ControlNodeKind::kParallelJoin);
    join.inputs = {exec_pin("branch_a", PinDirection::kInput),
                   exec_pin("branch_b", PinDirection::kInput)};
    join.outputs.push_back(exec_pin("completed", PinDirection::kOutput));
    auto done = flow_node("return", ControlNodeKind::kReturn);
    done.inputs.push_back(exec_pin("in", PinDirection::kInput));
    graph.nodes = {entry, fork, branch_a, branch_b, join, done};
    graph.edges = {
        exec_edge("entry-fork", "entry", "out", "fork", "in"),
        exec_edge("fork-a", "fork", "branch_a", "a", "in"),
        exec_edge("fork-b", "fork", "branch_b", "b", "in"),
        exec_edge("a-join", "a", "out", "join", "branch_a"),
        exec_edge("b-join", "b", "out", "join", "branch_b"),
        exec_edge("join-return", "join", "completed", "return", "in"),
    };

    GraphCompiler compiler;
    const auto result = compiler.compile(graph, relaxed_options());
    const auto diagnostic_message =
        result.diagnostics.empty() ? std::string{} : result.diagnostics.front().message;
    INFO(diagnostic_message);
    REQUIRE(result.ok());
    REQUIRE(result.plan->version == 6U);
    REQUIRE(result.plan->control_flow.parallel_groups.size() == 1U);
    CHECK(result.plan->control_flow.parallel_groups.front().branch_ids ==
          std::vector<std::string>{"branch_a", "branch_b"});
    CHECK(validate_execution_plan(*result.plan).empty());

    graph.find_node("a")->language.kind = LanguageNodeKind::kStateWrite;
    graph.find_node("a")->language.state_id = "shared-state";
    graph.find_node("b")->language.kind = LanguageNodeKind::kStateWrite;
    graph.find_node("b")->language.state_id = "shared-state";
    const auto conflicting = compiler.compile(graph, relaxed_options());
    REQUIRE_FALSE(conflicting.ok());
    CHECK(std::any_of(conflicting.diagnostics.begin(), conflicting.diagnostics.end(),
                      [](const auto& diagnostic) {
                          return diagnostic.code == "OO-COMPILER-PARALLEL-005";
                      }));
}

TEST_CASE("GraphCompiler v5 compiles default and explicit failure outcome routes",
          "[compiler][hybrid][outcome]") {
    auto graph = simple_hybrid_graph();
    auto* action = graph.find_node("action");
    REQUIRE(action != nullptr);
    action->outputs.clear();
    action->outputs = {
        outcome_pin("done", ExecOutcomeClass::kSuccess, true),
        outcome_pin("failed", ExecOutcomeClass::kFailure),
    };
    auto* return_node = graph.find_node("return");
    REQUIRE(return_node != nullptr);
    for (auto& edge : graph.edges) {
        if (edge.from_node_id == "action") edge.from_pin_id = "done";
    }

    GraphCompiler compiler;
    auto result = compiler.compile(graph, relaxed_options());
    REQUIRE(result.ok());
    REQUIRE(result.plan->version == 5U);
    const auto default_route =
        std::find_if(result.plan->control_flow.outcome_routes.begin(),
                     result.plan->control_flow.outcome_routes.end(), [](const auto& route) {
                         return route.source_node_id == "action" && route.outcome_id == "failed";
                     });
    REQUIRE(default_route != result.plan->control_flow.outcome_routes.end());
    REQUIRE(default_route->route_kind == OutcomeRouteKind::kGraphFailed);

    graph.edges.push_back(exec_edge("action-failed-return", "action", "failed", "return", "in"));
    result = compiler.compile(graph, relaxed_options());
    REQUIRE(result.ok());
    const auto explicit_route =
        std::find_if(result.plan->control_flow.outcome_routes.begin(),
                     result.plan->control_flow.outcome_routes.end(), [](const auto& route) {
                         return route.source_node_id == "action" && route.outcome_id == "failed";
                     });
    REQUIRE(explicit_route != result.plan->control_flow.outcome_routes.end());
    REQUIRE(explicit_route->route_kind == OutcomeRouteKind::kExplicitSuccessor);
    REQUIRE(explicit_route->successor_edge_id == "action-failed-return");
}

TEST_CASE("GraphCompiler rejects arbitrary exec cycles", "[compiler][hybrid][defensive]") {
    auto graph = simple_hybrid_graph();
    graph.edges.pop_back();
    graph.edges.push_back(exec_edge("action-entry", "action", "done", "entry", "out"));

    GraphCompiler compiler;
    const auto result = compiler.compile(graph, relaxed_options());
    REQUIRE_FALSE(result.ok());
}

TEST_CASE("GraphCompiler accepts only explicit Continue to Loop backedges", "[compiler][hybrid]") {
    Graph graph;
    graph.id = "hybrid.loop";
    graph.execution_model = GraphExecutionModel::kHybridToken;

    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out", PinDirection::kOutput));

    auto loop = flow_node("loop", ControlNodeKind::kForEach);
    loop.control.max_iterations = 8;
    loop.control.max_elapsed_ms = 1000;
    loop.control.parameter_pin_id = "items";
    loop.control.body_entry_pin_id = "body";
    loop.inputs = {
        exec_pin("in", PinDirection::kInput),
        exec_pin("continue", PinDirection::kInput),
        data_pin("items", PinDirection::kInput),
    };
    loop.outputs = {
        exec_pin("body", PinDirection::kOutput),
        exec_pin("completed", PinDirection::kOutput),
        data_pin("item", PinDirection::kOutput),
        data_pin("index", PinDirection::kOutput, "int64"),
    };

    auto action = action_node("step");
    auto continue_node = flow_node("continue", ControlNodeKind::kContinue);
    continue_node.inputs.push_back(exec_pin("in", PinDirection::kInput));
    continue_node.outputs.push_back(exec_pin("out", PinDirection::kOutput));
    auto done = flow_node("return", ControlNodeKind::kReturn);
    done.inputs.push_back(exec_pin("in", PinDirection::kInput));

    graph.nodes = {entry, loop, action, continue_node, done};
    graph.edges = {
        exec_edge("entry-loop", "entry", "out", "loop", "in"),
        exec_edge("loop-step", "loop", "body", "step", "in"),
        exec_edge("step-continue", "step", "done", "continue", "in"),
        exec_edge("continue-loop", "continue", "out", "loop", "continue"),
        exec_edge("loop-return", "loop", "completed", "return", "in"),
    };

    GraphCompiler compiler;
    const auto result = compiler.compile(graph, relaxed_options());
    REQUIRE(result.ok());
    REQUIRE(result.plan->control_flow.loops.size() == 1);
    REQUIRE(result.plan->control_flow.loops.front().node_id == "loop");
    REQUIRE(result.plan->control_flow.loops.front().max_iterations == 8);
}

TEST_CASE("GraphCompiler accepts an explicit Break to its enclosing loop",
          "[compiler][hybrid][loop]") {
    Graph graph;
    graph.id = "hybrid.break";
    graph.execution_model = GraphExecutionModel::kHybridToken;

    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out", PinDirection::kOutput));
    auto loop = flow_node("loop", ControlNodeKind::kWhile);
    loop.control.max_iterations = 8;
    loop.control.max_elapsed_ms = 1000;
    loop.control.condition_pin_id = "condition";
    loop.control.body_entry_pin_id = "body";
    loop.inputs = {exec_pin("in", PinDirection::kInput), exec_pin("continue", PinDirection::kInput),
                   exec_pin("break", PinDirection::kInput),
                   data_pin("condition", PinDirection::kInput, "bool")};
    loop.outputs = {exec_pin("body", PinDirection::kOutput),
                    exec_pin("completed", PinDirection::kOutput)};
    auto break_node = flow_node("break", ControlNodeKind::kBreak);
    break_node.inputs.push_back(exec_pin("in", PinDirection::kInput));
    break_node.outputs.push_back(exec_pin("out", PinDirection::kOutput));
    auto done = flow_node("return", ControlNodeKind::kReturn);
    done.inputs.push_back(exec_pin("in", PinDirection::kInput));

    graph.nodes = {entry, loop, break_node, done};
    graph.edges = {
        exec_edge("entry-loop", "entry", "out", "loop", "in"),
        exec_edge("loop-break", "loop", "body", "break", "in"),
        exec_edge("break-loop", "break", "out", "loop", "break"),
        exec_edge("loop-return", "loop", "completed", "return", "in"),
    };

    GraphCompiler compiler;
    const auto result = compiler.compile(graph, relaxed_options());
    REQUIRE(result.ok());
}

TEST_CASE("GraphCompiler rejects a Break routed to an unrelated loop",
          "[compiler][hybrid][loop][defensive]") {
    Graph graph;
    graph.id = "hybrid.cross-loop-break";
    graph.execution_model = GraphExecutionModel::kHybridToken;

    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out", PinDirection::kOutput));
    auto loop_a = flow_node("loop_a", ControlNodeKind::kWhile);
    loop_a.control.max_iterations = 8;
    loop_a.control.max_elapsed_ms = 1000;
    loop_a.control.condition_pin_id = "condition";
    loop_a.control.body_entry_pin_id = "body";
    loop_a.inputs = {exec_pin("in", PinDirection::kInput),
                     exec_pin("continue", PinDirection::kInput),
                     exec_pin("break", PinDirection::kInput),
                     data_pin("condition", PinDirection::kInput, "bool")};
    loop_a.outputs = {exec_pin("body", PinDirection::kOutput),
                      exec_pin("completed", PinDirection::kOutput)};
    auto loop_b = loop_a;
    loop_b.id = "loop_b";
    auto break_node = flow_node("break", ControlNodeKind::kBreak);
    break_node.inputs.push_back(exec_pin("in", PinDirection::kInput));
    break_node.outputs.push_back(exec_pin("out", PinDirection::kOutput));
    auto done = flow_node("return", ControlNodeKind::kReturn);
    done.inputs.push_back(exec_pin("in", PinDirection::kInput));

    graph.nodes = {entry, loop_a, loop_b, break_node, done};
    graph.edges = {
        exec_edge("entry-loop-a", "entry", "out", "loop_a", "in"),
        exec_edge("loop-a-break", "loop_a", "body", "break", "in"),
        exec_edge("break-loop-b", "break", "out", "loop_b", "break"),
        exec_edge("loop-a-loop-b", "loop_a", "completed", "loop_b", "in"),
        exec_edge("loop-b-return", "loop_b", "completed", "return", "in"),
    };

    GraphCompiler compiler;
    const auto result = compiler.compile(graph, relaxed_options());
    REQUIRE_FALSE(result.ok());
    REQUIRE(std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "OO-COMPILER-HYBRID-007"; }));
}

TEST_CASE("GraphCompiler rejects stateful scheduled pure-data nodes",
          "[compiler][hybrid][pure][defensive]") {
    auto graph = simple_hybrid_graph();
    auto& action = graph.nodes[1];
    action.activation_mode = NodeActivationMode::kPureData;
    action.execution.stateful = true;
    action.execution.deterministic = false;
    action.execution.mode = openocean::simulation::NodeExecutionMode::kEventDriven;

    GraphCompiler compiler;
    const auto result = compiler.compile(graph, relaxed_options());

    REQUIRE_FALSE(result.ok());
    REQUIRE(std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "OO-COMPILER-HYBRID-008"; }));
}

TEST_CASE("GraphCompiler rejects a loop body path without an explicit exit",
          "[compiler][hybrid][loop][defensive]") {
    Graph graph;
    graph.id = "hybrid.loop.dead-end";
    graph.execution_model = GraphExecutionModel::kHybridToken;
    auto entry = flow_node("entry", ControlNodeKind::kEntry);
    entry.outputs.push_back(exec_pin("out", PinDirection::kOutput));
    auto loop = flow_node("loop", ControlNodeKind::kForEach);
    loop.control.max_iterations = 8;
    loop.control.max_elapsed_ms = 1000;
    loop.control.parameter_pin_id = "items";
    loop.control.body_entry_pin_id = "body";
    loop.inputs = {exec_pin("in", PinDirection::kInput), exec_pin("continue", PinDirection::kInput),
                   exec_pin("break", PinDirection::kInput),
                   data_pin("items", PinDirection::kInput)};
    loop.outputs = {exec_pin("body", PinDirection::kOutput),
                    exec_pin("completed", PinDirection::kOutput)};
    auto dead_end = action_node("dead_end");
    auto done = flow_node("return", ControlNodeKind::kReturn);
    done.inputs.push_back(exec_pin("in", PinDirection::kInput));
    graph.nodes = {entry, loop, dead_end, done};
    graph.edges = {
        exec_edge("entry-loop", "entry", "out", "loop", "in"),
        exec_edge("loop-dead", "loop", "body", "dead_end", "in"),
        exec_edge("loop-done", "loop", "completed", "return", "in"),
    };

    GraphCompiler compiler;
    const auto result = compiler.compile(graph, relaxed_options());

    REQUIRE_FALSE(result.ok());
    REQUIRE(std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "OO-COMPILER-HYBRID-009"; }));
}

TEST_CASE("BlueprintDocument preserves hybrid ExecutionPlan v5", "[compiler][hybrid][document]") {
    auto document = BlueprintDocument::from_graph(simple_hybrid_graph());
    REQUIRE(document.ok());
    REQUIRE(document.value().refresh_content_digest().ok());

    GraphCompiler compiler;
    const auto result = compiler.compile(document.value(), relaxed_options());
    REQUIRE(result.ok());
    REQUIRE(result.plan->version == 5);
    REQUIRE(result.plan->execution_model == GraphExecutionModel::kHybridToken);
    REQUIRE(result.plan->context_schema_version == 1);
}

namespace {
Graph branch_value_graph(bool merge) {
    auto graph = simple_hybrid_graph();
    graph.nodes.erase(graph.nodes.begin() + 1);
    auto branch = flow_node("branch", ControlNodeKind::kIf);
    branch.control.condition_pin_id = "condition";
    branch.inputs = {exec_pin("in", PinDirection::kInput),
                     data_pin("condition", PinDirection::kInput, "bool")};
    branch.outputs = {exec_pin("then", PinDirection::kOutput),
                      exec_pin("else", PinDirection::kOutput)};
    auto left = action_node("left");
    auto right = action_node("right");
    left.outputs.push_back(data_pin("value", PinDirection::kOutput));
    right.outputs.push_back(data_pin("value", PinDirection::kOutput));
    auto join = flow_node("join", merge ? ControlNodeKind::kPhi : ControlNodeKind::kReturn);
    join.inputs = {exec_pin("left", PinDirection::kInput), exec_pin("right", PinDirection::kInput),
                   data_pin("a", PinDirection::kInput), data_pin("b", PinDirection::kInput)};
    if (merge) join.outputs.push_back(data_pin("value", PinDirection::kOutput));
    graph.nodes = {graph.nodes.front(), branch, left, right, join};
    graph.edges = {exec_edge("start", "entry", "out", "branch", "in"),
                   exec_edge("then", "branch", "then", "left", "in"),
                   exec_edge("else", "branch", "else", "right", "in"),
                   exec_edge("left-join", "left", "done", "join", "left"),
                   exec_edge("right-join", "right", "done", "join", "right")};
    auto value = exec_edge("left-value", "left", "value", "join", "a");
    value.kind = EdgeKind::kData;
    graph.edges.push_back(value);
    value = exec_edge("right-value", "right", "value", "join", "b");
    value.kind = EdgeKind::kData;
    graph.edges.push_back(value);
    return graph;
}
}  // namespace

TEST_CASE("control path availability rejects branch values without Phi",
          "[compiler][hybrid][defensive]") {
    GraphCompiler compiler;
    auto graph = branch_value_graph(false);
    auto result = compiler.compile(graph, relaxed_options());
    REQUIRE_FALSE(result.ok());
    CHECK(std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(), [](const auto& diagnostic) {
            return diagnostic.code == "OO-COMPILER-HYBRID-012" && diagnostic.node_id == "join" &&
                   !diagnostic.field_path.empty() && !diagnostic.suggestion.empty();
        }));
    graph = branch_value_graph(true);
    result = compiler.compile(graph, relaxed_options());
    for (const auto& diagnostic : result.diagnostics)
        INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(result.ok());
    std::reverse(graph.nodes.begin(), graph.nodes.end());
    std::reverse(graph.edges.begin(), graph.edges.end());
    CHECK(compiler.compile(Graph::from_json(graph.to_json()), relaxed_options()).ok());
    graph.edges.erase(std::remove_if(graph.edges.begin(), graph.edges.end(),
                                     [](const auto& edge) { return edge.id == "right-value"; }),
                      graph.edges.end());
    result = compiler.compile(graph, relaxed_options());
    REQUIRE_FALSE(result.ok());
    CHECK(std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "OO-COMPILER-HYBRID-013"; }));
}

TEST_CASE("lazy pure dependencies do not hide unavailable branch data",
          "[compiler][hybrid][defensive]") {
    auto graph = branch_value_graph(false);
    auto pure = action_node("pure");
    pure.activation_mode = NodeActivationMode::kPureData;
    pure.inputs = {data_pin("in", PinDirection::kInput)};
    pure.outputs = {data_pin("value", PinDirection::kOutput)};
    graph.nodes.push_back(pure);
    for (auto& edge : graph.edges) {
        if (edge.id == "left-value") {
            edge.to_node_id = "pure";
            edge.to_pin_id = "in";
        }
    }
    auto edge = exec_edge("pure-join", "pure", "value", "join", "a");
    edge.kind = EdgeKind::kData;
    graph.edges.push_back(edge);
    const auto result = GraphCompiler{}.compile(graph, relaxed_options());
    CHECK_FALSE(result.ok());
    CHECK(std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                      [](const auto& diagnostic) {
                          return diagnostic.code == "OO-COMPILER-HYBRID-012" &&
                                 diagnostic.field_path == "edges.left-value";
                      }));
}

TEST_CASE("bounded branch reference model agrees with definite availability",
          "[compiler][hybrid][property]") {
    // Exhaust all producer subsets on the two paths of a branch. The reference
    // model is the intersection of values produced by enumerated executions.
    for (unsigned subset = 1; subset < 4; ++subset) {
        auto graph = branch_value_graph(false);
        std::erase_if(graph.edges, [&](const auto& edge) {
            return (edge.id == "left-value" && (subset & 1U) == 0U) ||
                   (edge.id == "right-value" && (subset & 2U) == 0U);
        });
        bool reference_safe = true;
        for (unsigned path = 0; path < 2; ++path) {
            const unsigned produced = 1U << path;
            reference_safe = reference_safe && (subset & produced) == subset;
        }
        for (int permutation = 0; permutation < 2; ++permutation) {
            CHECK(GraphCompiler{}.compile(graph, relaxed_options()).ok() == reference_safe);
            std::reverse(graph.nodes.begin(), graph.nodes.end());
        }
    }
}

TEST_CASE("nested loop transfers target only the active innermost loop",
          "[compiler][hybrid][loop][defensive]") {
    auto graph = simple_hybrid_graph();
    auto make_loop = [](std::string name) {
        auto loop = flow_node(std::move(name), ControlNodeKind::kForEach);
        loop.control.max_iterations = 8;
        loop.control.max_elapsed_ms = 1000;
        loop.control.parameter_pin_id = "items";
        loop.inputs = {exec_pin("in", PinDirection::kInput),
                       exec_pin("continue", PinDirection::kInput),
                       data_pin("items", PinDirection::kInput)};
        loop.outputs = {exec_pin("body", PinDirection::kOutput),
                        exec_pin("completed", PinDirection::kOutput)};
        return loop;
    };
    auto inner_continue = flow_node("inner_continue", ControlNodeKind::kContinue);
    inner_continue.inputs = {exec_pin("in", PinDirection::kInput)};
    inner_continue.outputs = {exec_pin("out", PinDirection::kOutput)};
    auto outer_continue = inner_continue;
    outer_continue.id = "outer_continue";
    graph.nodes = {graph.nodes.front(), make_loop("outer"), make_loop("inner"),
                   inner_continue,      outer_continue,     graph.nodes.back()};
    graph.edges = {exec_edge("start", "entry", "out", "outer", "in"),
                   exec_edge("outer-body", "outer", "body", "inner", "in"),
                   exec_edge("inner-body", "inner", "body", "inner_continue", "in"),
                   exec_edge("inner-back", "inner_continue", "out", "inner", "continue"),
                   exec_edge("inner-complete", "inner", "completed", "outer_continue", "in"),
                   exec_edge("outer-back", "outer_continue", "out", "outer", "continue"),
                   exec_edge("outer-complete", "outer", "completed", "return", "in")};
    auto result = GraphCompiler{}.compile(graph, relaxed_options());
    REQUIRE(result.ok());
    for (auto& edge : graph.edges) {
        if (edge.id == "inner-back") edge.to_node_id = "outer";
    }
    result = GraphCompiler{}.compile(graph, relaxed_options());
    CHECK_FALSE(result.ok());
    CHECK(std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                      [](const auto& diagnostic) {
                          return diagnostic.code == "OO-COMPILER-HYBRID-011" &&
                                 diagnostic.node_id == "inner_continue";
                      }));
}

TEST_CASE("serialized plan validation cannot bypass control path availability",
          "[compiler][hybrid][defensive]") {
    const auto compiled = GraphCompiler{}.compile(branch_value_graph(true), relaxed_options());
    REQUIRE(compiled.ok());
    auto encoded = nlohmann::json(*compiled.plan);
    auto plan = encoded.get<ExecutionPlan>();
    for (auto& node : plan.nodes) {
        if (node.node_id == "join") node.control.kind = ControlNodeKind::kReturn;
    }
    const auto diagnostics = validate_execution_plan(plan);
    CHECK(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.code == "OO-COMPILER-HYBRID-012" && diagnostic.node_id == "join";
    }));
}

TEST_CASE("hybrid conditions reject nonboolean contracts before activation",
          "[compiler][hybrid][defensive]") {
    auto graph = branch_value_graph(true);
    graph.find_node("branch")->inputs.back().type_id = "int64";
    const auto result = GraphCompiler{}.compile(graph, relaxed_options());
    CHECK_FALSE(result.ok());
    CHECK(std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(), [](const auto& diagnostic) {
            return diagnostic.code == "OO-COMPILER-HYBRID-014" && diagnostic.pin_id == "condition";
        }));
}
