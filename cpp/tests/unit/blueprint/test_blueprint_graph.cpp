#include "openocean/blueprint/serializer.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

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
    n.plugin_id = "openocean.mock.sonar";
    n.plugin_version = "1.0.0";
    n.abi_version = "m19";
    n.metadata.position_x = 120.0;
    n.metadata.position_y = 80.0;
    return n;
}

Edge edge(std::string id,
          std::string from_node_id,
          std::string from_pin_id,
          std::string to_node_id,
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

Graph sonar_mock_graph() {
    Graph graph;
    graph.id = "sonar_mock_workflow";
    graph.metadata.name = "Sonar Mock Workflow";
    graph.metadata.version = 1;
    graph.metadata.description = "Compile-only expression graph for M03-M05.";
    graph.metadata.ui["layout"] = "react_flow";

    auto source = node("manual_source", "ManualSource");
    source.dataset_mapping_id = "source_csv_mapping_v1";
    source.adapter_id = "source_csv_adapter";
    source.input_mode = "offline_file";
    source.outputs.push_back(output_pin("source", "SourceState", "acoustics.SourceState"));

    auto environment = node("static_environment", "StaticEnvironment");
    environment.outputs.push_back(output_pin("environment", "EnvironmentState", "acoustics.EnvironmentState"));

    auto propagation = node("ray_propagation", "RayPropagationMock");
    propagation.adapter_id = "ray_mock_adapter";
    propagation.inputs.push_back(input_pin("source", "SourceState", "acoustics.SourceState"));
    propagation.inputs.push_back(input_pin("environment", "EnvironmentState", "acoustics.EnvironmentState"));
    propagation.outputs.push_back(output_pin("propagation_product", "PropagationProduct",
                                             "acoustics.PropagationProduct"));

    auto synthesizer = node("time_domain_synthesizer", "TimeDomainSynthesizer");
    synthesizer.inputs.push_back(input_pin("propagation_product", "PropagationProduct",
                                           "acoustics.PropagationProduct"));
    synthesizer.outputs.push_back(output_pin("array_timeseries", "ArrayTimeSeries", "signal.ArrayTimeSeries"));

    auto beamformer = node("beamformer", "Beamformer");
    beamformer.inputs.push_back(input_pin("array_timeseries", "ArrayTimeSeries", "signal.ArrayTimeSeries"));
    beamformer.outputs.push_back(output_pin("doa_estimate", "ProcessingResult", "signal.ProcessingResult"));

    REQUIRE(graph.add_node(std::move(source)));
    REQUIRE(graph.add_node(std::move(environment)));
    REQUIRE(graph.add_node(std::move(propagation)));
    REQUIRE(graph.add_node(std::move(synthesizer)));
    REQUIRE(graph.add_node(std::move(beamformer)));

    REQUIRE(graph.add_edge(edge("e_source_to_propagation", "manual_source", "source",
                                "ray_propagation", "source")));
    REQUIRE(graph.add_edge(edge("e_environment_to_propagation", "static_environment", "environment",
                                "ray_propagation", "environment")));
    REQUIRE(graph.add_edge(edge("e_propagation_to_synth", "ray_propagation", "propagation_product",
                                "time_domain_synthesizer", "propagation_product")));
    REQUIRE(graph.add_edge(edge("e_synth_to_beamformer", "time_domain_synthesizer", "array_timeseries",
                                "beamformer", "array_timeseries")));

    graph.subgraphs.push_back(SubGraph{
        .id = "sg_forward_chain",
        .display_name = "Forward sonar chain",
        .node_ids = {"manual_source", "static_environment", "ray_propagation",
                     "time_domain_synthesizer", "beamformer"},
        .edge_ids = {"e_source_to_propagation", "e_environment_to_propagation",
                     "e_propagation_to_synth", "e_synth_to_beamformer"},
        .comment = "User expression layer only; runtime consumes ExecutionPlan later.",
    });

    return graph;
}

}  // namespace

TEST_CASE("BlueprintGraph: add, find, and remove graph entities", "[unit][blueprint]") {
    auto graph = sonar_mock_graph();

    REQUIRE(graph.find_node("ray_propagation") != nullptr);
    REQUIRE(graph.find_pin("ray_propagation", "propagation_product") != nullptr);
    REQUIRE(graph.find_edge("e_propagation_to_synth") != nullptr);

    REQUIRE(graph.remove_edge("e_synth_to_beamformer"));
    REQUIRE(graph.find_edge("e_synth_to_beamformer") == nullptr);

    REQUIRE(graph.remove_node("time_domain_synthesizer"));
    REQUIRE(graph.find_node("time_domain_synthesizer") == nullptr);
    REQUIRE(graph.find_edge("e_propagation_to_synth") == nullptr);
}

TEST_CASE("BlueprintGraph: GraphSerializer round-trip preserves SDK and UI references", "[unit][blueprint]") {
    auto graph = sonar_mock_graph();
    auto parsed = GraphSerializer::from_json(GraphSerializer::to_json(graph));

    REQUIRE(parsed == graph);
    REQUIRE(parsed.find_node("manual_source")->adapter_id == "source_csv_adapter");
    REQUIRE(parsed.find_node("manual_source")->dataset_mapping_id == "source_csv_mapping_v1");
    REQUIRE(parsed.find_node("manual_source")->input_mode == "offline_file");
    REQUIRE(parsed.find_node("manual_source")->plugin_version == "1.0.0");
    REQUIRE(parsed.find_node("manual_source")->abi_version == "m19");
    REQUIRE(parsed.metadata.ui.at("layout") == "react_flow");
}

TEST_CASE("BlueprintGraph: edge field bindings round-trip for editor-authored mapping",
          "[unit][blueprint][m16]") {
    auto graph = sonar_mock_graph();
    REQUIRE_FALSE(graph.edges.empty());

    openocean::contracts::FieldBinding binding;
    binding.target_field = "pressure_samples";
    binding.source = openocean::contracts::BindingSource::upstream_field(
        "ray_propagation", "pressure_grid");
    binding.mapping.operations.push_back(openocean::contracts::MappingOperation{
        .kind = openocean::contracts::MappingOperationKind::kSelect,
        .argument = "receiver.0",
    });
    graph.edges[0].field_bindings.push_back(binding);

    auto parsed = GraphSerializer::from_json(GraphSerializer::to_json(graph));

    REQUIRE(parsed == graph);
    REQUIRE(parsed.edges[0].field_bindings.size() == 1);
    REQUIRE(parsed.edges[0].field_bindings[0].target_field == "pressure_samples");
    REQUIRE(parsed.edges[0].field_bindings[0].mapping.operations[0].kind ==
            openocean::contracts::MappingOperationKind::kSelect);
}

TEST_CASE("BlueprintGraph: control spec round-trip preserves UE5-like control semantics",
          "[unit][blueprint][control]") {
    auto graph = sonar_mock_graph();
    auto* control_node = graph.find_node("ray_propagation");
    REQUIRE(control_node != nullptr);
    control_node->control.kind = ControlNodeKind::kForEach;
    control_node->control.max_iterations = 16;
    control_node->control.max_elapsed_ms = 2500;
    control_node->control.parameter_pin_id = "source";
    control_node->control.body_entry_pin_id = "exec_in";
    control_node->control.attributes["sweep"] = "range_m";

    auto parsed = GraphSerializer::from_json(GraphSerializer::to_json(graph));

    REQUIRE(parsed == graph);
    const auto* parsed_node = parsed.find_node("ray_propagation");
    REQUIRE(parsed_node != nullptr);
    REQUIRE(parsed_node->control.kind == ControlNodeKind::kForEach);
    REQUIRE(parsed_node->control.max_iterations == 16);
    REQUIRE(parsed_node->control.max_elapsed_ms == 2500);
    REQUIRE(parsed_node->control.parameter_pin_id == "source");
    REQUIRE(parsed_node->control.body_entry_pin_id == "exec_in");
    REQUIRE(parsed_node->control.attributes.at("sweep") == "range_m");
}

TEST_CASE("BlueprintGraph: nlohmann ADL conversion preserves graph semantics", "[unit][blueprint]") {
    auto graph = sonar_mock_graph();
    nlohmann::json json = graph;
    auto parsed = json.get<Graph>();

    REQUIRE(parsed == graph);
}

TEST_CASE("BlueprintGraph: validation accepts the sonar mock expression graph", "[unit][blueprint]") {
    auto graph = sonar_mock_graph();
    auto result = graph.validate();

    REQUIRE(result.ok());
    REQUIRE(result.diagnostics.empty());
}

TEST_CASE("BlueprintGraph: validation reports duplicate nodes and dangling edges", "[unit][blueprint]") {
    auto graph = sonar_mock_graph();
    graph.nodes.push_back(graph.nodes.front());
    graph.edges.push_back(edge("dangling", "missing_node", "source", "ray_propagation", "source"));

    auto result = graph.validate();

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics.size() >= 2);
    REQUIRE(result.diagnostics[0].node_id == "manual_source");
    REQUIRE(result.diagnostics[0].field_path.find("nodes") != std::string::npos);
}

TEST_CASE("BlueprintGraph: validation rejects edge kind mismatches", "[unit][blueprint]") {
    auto graph = sonar_mock_graph();
    graph.edges[0].kind = EdgeKind::kExec;

    auto result = graph.validate();

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics.back().code == "OO-BLUEPRINT-EDGE-007");
    REQUIRE(result.diagnostics.back().pin_id == "source");
}
