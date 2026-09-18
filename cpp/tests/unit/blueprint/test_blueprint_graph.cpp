#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "openocean/blueprint/serializer.hpp"
#include "openocean/compiler/graph_compiler.hpp"

using namespace openocean::blueprint;

namespace {

Pin input_pin(std::string id, std::string schema_id, std::string type_id) {
    Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = PinDirection::kInput;
    pin.kind = PinKind::kData;
    pin.schema_id = std::move(schema_id);
    pin.type_id = std::move(type_id);
    return pin;
}

Pin output_pin(std::string id, std::string schema_id, std::string type_id) {
    Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = PinDirection::kOutput;
    pin.kind = PinKind::kData;
    pin.schema_id = std::move(schema_id);
    pin.type_id = std::move(type_id);
    return pin;
}

Node node(std::string id, std::string manifest_node_id) {
    Node n;
    n.id = std::move(id);
    n.manifest_node_id = std::move(manifest_node_id);
    n.display_name = n.manifest_node_id;
    n.plugin_id = "openocean.mock.pipeline";
    n.plugin_version = "1.0.0";
    n.abi_version = "m19";
    n.metadata.position_x = 120.0;
    n.metadata.position_y = 80.0;
    return n;
}

Edge edge(std::string id, std::string from_node_id, std::string from_pin_id, std::string to_node_id,
          std::string to_pin_id) {
    Edge e;
    e.id = std::move(id);
    e.from_node_id = std::move(from_node_id);
    e.from_pin_id = std::move(from_pin_id);
    e.to_node_id = std::move(to_node_id);
    e.to_pin_id = std::move(to_pin_id);
    e.kind = EdgeKind::kData;
    return e;
}

Graph pipeline_mock_graph() {
    Graph graph;
    graph.id = "generic_pipeline_workflow";
    graph.metadata.name = "Generic Pipeline Workflow";
    graph.metadata.version = 1;
    graph.metadata.description = "Compile-only expression graph for M03-M05.";
    graph.metadata.ui["layout"] = "react_flow";

    auto source = node("input_source", "InputSource");
    source.dataset_mapping_id = "input_mapping_v1";
    source.adapter_id = "file_input_adapter";
    source.input_mode = "offline_file";
    source.outputs.push_back(output_pin("output", "InputState", "pipeline.InputState"));

    auto config = node("config_source", "ConfigSource");
    config.outputs.push_back(output_pin("output", "ConfigState", "pipeline.ConfigState"));

    auto processor = node("processor", "DataProcessor");
    processor.adapter_id = "processor_adapter";
    processor.inputs.push_back(input_pin("input", "InputState", "pipeline.InputState"));
    processor.inputs.push_back(input_pin("config", "ConfigState", "pipeline.ConfigState"));
    processor.outputs.push_back(output_pin("output", "ProcessedData", "pipeline.ProcessedData"));

    auto formatter = node("formatter", "ResultFormatter");
    formatter.inputs.push_back(input_pin("input", "ProcessedData", "pipeline.ProcessedData"));
    formatter.outputs.push_back(
        output_pin("output", "FormattedResult", "pipeline.FormattedResult"));

    auto writer = node("writer", "ResultWriter");
    writer.inputs.push_back(input_pin("input", "FormattedResult", "pipeline.FormattedResult"));
    writer.outputs.push_back(output_pin("record", "ExportRecord", "pipeline.ExportRecord"));

    REQUIRE(graph.add_node(std::move(source)));
    REQUIRE(graph.add_node(std::move(config)));
    REQUIRE(graph.add_node(std::move(processor)));
    REQUIRE(graph.add_node(std::move(formatter)));
    REQUIRE(graph.add_node(std::move(writer)));

    REQUIRE(graph.add_edge(
        edge("e_input_to_processor", "input_source", "output", "processor", "input")));
    REQUIRE(graph.add_edge(
        edge("e_config_to_processor", "config_source", "output", "processor", "config")));
    REQUIRE(graph.add_edge(
        edge("e_processor_to_formatter", "processor", "output", "formatter", "input")));
    REQUIRE(
        graph.add_edge(edge("e_formatter_to_writer", "formatter", "output", "writer", "input")));

    graph.subgraphs.push_back(SubGraph{
        .id = "sg_processing_chain",
        .display_name = "Processing chain",
        .node_ids = {"input_source", "config_source", "processor", "formatter", "writer"},
        .edge_ids = {"e_input_to_processor", "e_config_to_processor", "e_processor_to_formatter",
                     "e_formatter_to_writer"},
        .comment = "User expression layer only; runtime consumes ExecutionPlan later.",
    });

    return graph;
}

}  // namespace

TEST_CASE("BlueprintGraph: add, find, and remove graph entities", "[unit][blueprint]") {
    auto graph = pipeline_mock_graph();

    REQUIRE(graph.find_node("processor") != nullptr);
    REQUIRE(graph.find_pin("processor", "output") != nullptr);
    REQUIRE(graph.find_edge("e_processor_to_formatter") != nullptr);

    REQUIRE(graph.remove_edge("e_formatter_to_writer"));
    REQUIRE(graph.find_edge("e_formatter_to_writer") == nullptr);

    REQUIRE(graph.remove_node("formatter"));
    REQUIRE(graph.find_node("formatter") == nullptr);
    REQUIRE(graph.find_edge("e_processor_to_formatter") == nullptr);
}

TEST_CASE("BlueprintGraph: GraphSerializer round-trip preserves SDK and UI references",
          "[unit][blueprint]") {
    auto graph = pipeline_mock_graph();
    auto parsed = GraphSerializer::from_json(GraphSerializer::to_json(graph));

    REQUIRE(parsed == graph);
    REQUIRE(parsed.find_node("input_source")->adapter_id == "file_input_adapter");
    REQUIRE(parsed.find_node("input_source")->dataset_mapping_id == "input_mapping_v1");
    REQUIRE(parsed.find_node("input_source")->input_mode == "offline_file");
    REQUIRE(parsed.find_node("input_source")->plugin_version == "1.0.0");
    REQUIRE(parsed.find_node("input_source")->abi_version == "m19");
    REQUIRE(parsed.metadata.ui.at("layout") == "react_flow");
}

TEST_CASE("BlueprintGraph: edge field bindings round-trip for editor-authored mapping",
          "[unit][blueprint][m16]") {
    auto graph = pipeline_mock_graph();
    REQUIRE_FALSE(graph.edges.empty());

    openocean::contracts::FieldBinding binding;
    binding.target_field = "selected_samples";
    binding.source =
        openocean::contracts::BindingSource::upstream_field("processor", "result.value");
    binding.mapping.operations.push_back(openocean::contracts::MappingOperation{
        .kind = openocean::contracts::MappingOperationKind::kSelect,
        .argument = "receiver.0",
    });
    graph.edges[0].field_bindings.push_back(binding);

    auto parsed = GraphSerializer::from_json(GraphSerializer::to_json(graph));

    REQUIRE(parsed == graph);
    REQUIRE(parsed.edges[0].field_bindings.size() == 1);
    REQUIRE(parsed.edges[0].field_bindings[0].target_field == "selected_samples");
    REQUIRE(parsed.edges[0].field_bindings[0].mapping.operations[0].kind ==
            openocean::contracts::MappingOperationKind::kSelect);
}

TEST_CASE("BlueprintGraph: control spec round-trip preserves UE5-like control semantics",
          "[unit][blueprint][control]") {
    auto graph = pipeline_mock_graph();
    auto* control_node = graph.find_node("processor");
    REQUIRE(control_node != nullptr);
    control_node->control.kind = ControlNodeKind::kForEach;
    control_node->control.max_iterations = 16;
    control_node->control.max_elapsed_ms = 2500;
    control_node->control.parameter_pin_id = "input";
    control_node->control.body_entry_pin_id = "exec_in";
    control_node->control.attributes["sweep"] = "range_m";

    auto parsed = GraphSerializer::from_json(GraphSerializer::to_json(graph));

    REQUIRE(parsed == graph);
    const auto* parsed_node = parsed.find_node("processor");
    REQUIRE(parsed_node != nullptr);
    REQUIRE(parsed_node->control.kind == ControlNodeKind::kForEach);
    REQUIRE(parsed_node->control.max_iterations == 16);
    REQUIRE(parsed_node->control.max_elapsed_ms == 2500);
    REQUIRE(parsed_node->control.parameter_pin_id == "input");
    REQUIRE(parsed_node->control.body_entry_pin_id == "exec_in");
    REQUIRE(parsed_node->control.attributes.at("sweep") == "range_m");
}

TEST_CASE("BlueprintGraph: nlohmann ADL conversion preserves graph semantics",
          "[unit][blueprint]") {
    auto graph = pipeline_mock_graph();
    nlohmann::json json = graph;
    auto parsed = json.get<Graph>();

    REQUIRE(parsed == graph);
}

TEST_CASE("BlueprintGraph: persists graph failure policy and exec outcome semantics",
          "[unit][blueprint][control]") {
    Graph graph;
    graph.id = "control-policy";
    graph.execution_model = GraphExecutionModel::kHybridToken;
    graph.control_policy.unhandled_failure = UnhandledFailurePolicy::kGraphFailed;

    Node action;
    action.id = "action";
    Pin input;
    input.id = "in";
    input.display_name = "In";
    input.direction = PinDirection::kInput;
    input.kind = PinKind::kExec;
    action.inputs.push_back(input);
    Pin done;
    done.id = "done";
    done.display_name = "Done";
    done.direction = PinDirection::kOutput;
    done.kind = PinKind::kExec;
    done.exec = ExecPinSemantics{
        .outcome_id = "done",
        .outcome_class = ExecOutcomeClass::kSuccess,
        .terminal_allowed = true,
    };
    action.outputs.push_back(done);
    Pin failed;
    failed.id = "failed";
    failed.display_name = "Failed";
    failed.direction = PinDirection::kOutput;
    failed.kind = PinKind::kExec;
    failed.exec = ExecPinSemantics{
        .outcome_id = "failed",
        .outcome_class = ExecOutcomeClass::kFailure,
    };
    action.outputs.push_back(failed);
    graph.nodes.push_back(action);

    const auto restored = Graph::from_json(graph.to_json());
    REQUIRE(restored.control_policy.unhandled_failure == UnhandledFailurePolicy::kGraphFailed);
    REQUIRE(restored.nodes.size() == 1);
    REQUIRE(restored.nodes.front().outputs.at(0).exec.outcome_id == "done");
    REQUIRE(restored.nodes.front().outputs.at(0).exec.outcome_class == ExecOutcomeClass::kSuccess);
    REQUIRE(restored.nodes.front().outputs.at(0).exec.terminal_allowed);
    REQUIRE(restored.nodes.front().outputs.at(1).exec.outcome_class == ExecOutcomeClass::kFailure);

    const auto legacy = Graph::from_json(R"({"id":"legacy","nodes":[],"edges":[]})");
    REQUIRE(legacy.control_policy.unhandled_failure == UnhandledFailurePolicy::kGraphFailed);
}

TEST_CASE("BlueprintGraph: validation accepts a generic expression graph", "[unit][blueprint]") {
    auto graph = pipeline_mock_graph();
    auto result = graph.validate();

    REQUIRE(result.ok());
    REQUIRE(result.diagnostics.empty());
}

TEST_CASE("BlueprintGraph: validation rejects unsupported control policy versions",
          "[unit][blueprint][control]") {
    Graph graph;
    graph.id = "unsupported-policy";
    graph.execution_model = GraphExecutionModel::kHybridToken;
    graph.control_policy.version = 2;

    const auto result = graph.validate();

    REQUIRE_FALSE(result.ok());
    REQUIRE(std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "OO-BLUEPRINT-CONTROL-001"; }));
}

TEST_CASE("BlueprintGraph: validation requires formal outcomes on external action nodes",
          "[unit][blueprint][control]") {
    Graph graph;
    graph.id = "missing-action-outcomes";
    graph.execution_model = GraphExecutionModel::kHybridToken;

    Node action;
    action.id = "action";
    action.manifest_node_id = "Test.Action";
    action.activation_mode = NodeActivationMode::kExecAction;

    Pin in;
    in.id = "in";
    in.direction = PinDirection::kInput;
    in.kind = PinKind::kExec;
    action.inputs.push_back(in);

    Pin out;
    out.id = "out";
    out.direction = PinDirection::kOutput;
    out.kind = PinKind::kExec;
    action.outputs.push_back(out);
    graph.nodes.push_back(action);

    const auto result = graph.validate();

    REQUIRE_FALSE(result.ok());
    REQUIRE(std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "OO-BLUEPRINT-PIN-005"; }));
    REQUIRE(std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "OO-BLUEPRINT-CONTROL-003"; }));
    REQUIRE(std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "OO-BLUEPRINT-CONTROL-004"; }));
}

TEST_CASE("BlueprintGraph: validation reports duplicate nodes and dangling edges",
          "[unit][blueprint]") {
    auto graph = pipeline_mock_graph();
    graph.nodes.push_back(graph.nodes.front());
    graph.edges.push_back(edge("dangling", "missing_node", "output", "processor", "input"));

    auto result = graph.validate();

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics.size() >= 2);
    REQUIRE(result.diagnostics[0].node_id == "input_source");
    REQUIRE(result.diagnostics[0].field_path.find("nodes") != std::string::npos);
}

TEST_CASE("BlueprintGraph: validation rejects edge kind mismatches", "[unit][blueprint]") {
    auto graph = pipeline_mock_graph();
    graph.edges[0].kind = EdgeKind::kExec;

    auto result = graph.validate();

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics.back().code == "OO-BLUEPRINT-EDGE-007");
    REQUIRE(result.diagnostics.back().pin_id == "output");
}

namespace {
Graph typed_action_graph() {
    Graph graph;
    graph.id = "typed-actions";
    graph.execution_model = GraphExecutionModel::kHybridToken;
    auto exec = [](std::string id, PinDirection direction) {
        Pin value;
        value.id = std::move(id);
        value.kind = PinKind::kExec;
        value.direction = direction;
        return value;
    };
    auto entry = node("entry", "Flow.Entry");
    entry.control.kind = ControlNodeKind::kEntry;
    entry.outputs = {exec("out", PinDirection::kOutput)};
    auto action = node("action", "Test.Action");
    action.inputs = {exec("trigger", PinDirection::kInput)};
    auto success = exec("failed", PinDirection::kOutput);
    success.exec = {.outcome_id = "ready",
                    .outcome_class = ExecOutcomeClass::kSuccess,
                    .terminal_allowed = false};
    auto failure = exec("problem", PinDirection::kOutput);
    failure.exec = {.outcome_id = "execution_error",
                    .outcome_class = ExecOutcomeClass::kFailure,
                    .terminal_allowed = false};
    action.outputs = {success, failure};
    auto ret = node("return", "Flow.Return");
    ret.control.kind = ControlNodeKind::kReturn;
    ret.inputs = {exec("in", PinDirection::kInput)};
    graph.nodes = {entry, action, ret};
    auto start = edge("start", "entry", "out", "action", "trigger");
    start.kind = EdgeKind::kExec;
    auto finish = edge("finish", "action", "failed", "return", "in");
    finish.kind = EdgeKind::kExec;
    graph.edges = {start, finish};
    return graph;
}
}  // namespace

TEST_CASE("BlueprintGraph formal outcomes compile by class independent of pin and outcome names",
          "[unit][blueprint][compiler][outcome]") {
    const auto graph = typed_action_graph();
    REQUIRE(graph.validate().ok());
    const auto roundtrip = Graph::from_json(graph.to_json());
    REQUIRE(roundtrip == graph);
    REQUIRE(roundtrip.validate().ok());
    openocean::compiler::GraphCompiler compiler;
    auto result = compiler.compile(roundtrip);
    for (const auto& diagnostic : result.diagnostics) INFO(diagnostic.message);
    REQUIRE(result.ok());
    const nlohmann::json json = *result.plan;
    const auto plan = json.get<openocean::compiler::ExecutionPlan>();
    REQUIRE(plan.control_flow.outcome_routes.size() == 2);
    const auto success = std::find_if(
        plan.control_flow.outcome_routes.begin(), plan.control_flow.outcome_routes.end(),
        [](const auto& route) { return route.source_pin_id == "failed"; });
    REQUIRE(success != plan.control_flow.outcome_routes.end());
    CHECK(success->outcome_id == "ready");
    CHECK(success->outcome_class == ExecOutcomeClass::kSuccess);
    const auto failure = std::find_if(
        plan.control_flow.outcome_routes.begin(), plan.control_flow.outcome_routes.end(),
        [](const auto& route) { return route.source_pin_id == "problem"; });
    REQUIRE(failure != plan.control_flow.outcome_routes.end());
    CHECK(failure->outcome_id == "execution_error");
    CHECK(failure->route_kind == openocean::compiler::OutcomeRouteKind::kGraphFailed);
    auto incomplete = graph;
    incomplete.edges.pop_back();
    CHECK(compiler.validate_edit(incomplete).empty());
    CHECK_FALSE(compiler.compile(incomplete).ok());
}

TEST_CASE(
    "BlueprintGraph serialized action contracts reject absent or contradictory outcome semantics",
    "[unit][blueprint][outcome][defensive]") {
    for (unsigned mutation = 0; mutation < 5; ++mutation) {
        auto graph = typed_action_graph();
        auto& action = graph.nodes[1];
        if (mutation == 0) action.inputs.clear();
        if (mutation == 1) action.outputs[0].exec.outcome_class = ExecOutcomeClass::kNone;
        if (mutation == 2) action.outputs[1].exec.terminal_allowed = true;
        if (mutation == 3) action.outputs[1].exec.outcome_id = action.outputs[0].exec.outcome_id;
        if (mutation == 4) action.outputs.erase(action.outputs.begin() + 1);
        const auto validation = Graph::from_json(graph.to_json()).validate();
        CAPTURE(mutation);
        REQUIRE_FALSE(validation.ok());
        CHECK(std::any_of(validation.diagnostics.begin(), validation.diagnostics.end(),
                          [](const auto& diagnostic) {
                              return diagnostic.node_id == "action" &&
                                     !diagnostic.field_path.empty() &&
                                     !diagnostic.suggestion.empty();
                          }));
    }
}

TEST_CASE("Blueprint editor groups keep unique memberships and survive removal transactions",
          "[unit][blueprint][groups]") {
    auto graph = pipeline_mock_graph();
    graph.subgraphs.push_back(graph.subgraphs.front());
    CHECK_FALSE(graph.validate().ok());
    graph.subgraphs.pop_back();
    graph.subgraphs.front().node_ids.push_back("processor");
    CHECK_FALSE(graph.validate().ok());
    graph.subgraphs.front().node_ids.pop_back();
    graph.subgraphs.front().edge_ids.push_back(graph.edges.front().id);
    CHECK_FALSE(graph.validate().ok());
    graph.subgraphs.front().edge_ids.pop_back();
    REQUIRE(graph.remove_node("processor"));
    CHECK(graph.validate().ok());
    const auto edge_id = graph.edges.back().id;
    REQUIRE(graph.remove_edge(edge_id));
    CHECK(graph.validate().ok());
}

TEST_CASE("BlueprintGraph: malformed field bindings fail instead of disappearing",
          "[unit][blueprint][structured]") {
    auto graph = pipeline_mock_graph();
    auto object = graph.to_json_value();
    object["edges"][0]["field_bindings"] =
        nlohmann::json::array({{{"target_path", nlohmann::json::array({"literal.key", 0})},
                                {"target_field", "ambiguous.legacy"}}});
    REQUIRE(Graph::from_json_value(object).is_error());
    object["edges"][0]["field_bindings"] = "not-an-array";
    REQUIRE(Graph::from_json_value(object).is_error());
}
