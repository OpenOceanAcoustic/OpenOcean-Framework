#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <utility>

#include "openocean/cache/fingerprint.hpp"
#include "openocean/compiler/graph_compiler.hpp"
#include "openocean/contracts/adapter_contract.hpp"
#include "openocean/contracts/field_binding.hpp"
#include "openocean/contracts/payload_schema.hpp"
#include "openocean/identity/execution_identity.hpp"
#include "openocean/plugin/manifest.hpp"

using namespace openocean;
using namespace openocean::blueprint;
using namespace openocean::compiler;
using namespace openocean::types;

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

Pin exec_pin(std::string id, PinDirection direction) {
    Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = direction;
    pin.kind = PinKind::kExec;
    return pin;
}

Node node(std::string id, std::string manifest_node_id) {
    Node n;
    n.id = std::move(id);
    n.manifest_node_id = std::move(manifest_node_id);
    n.display_name = n.manifest_node_id;
    n.plugin_id = "openocean.mock.pipeline";
    n.contract_version = 1;
    return n;
}

Edge edge(std::string id, std::string from_node_id, std::string from_pin_id, std::string to_node_id,
          std::string to_pin_id, EdgeKind kind = EdgeKind::kData) {
    Edge e;
    e.id = std::move(id);
    e.from_node_id = std::move(from_node_id);
    e.from_pin_id = std::move(from_pin_id);
    e.to_node_id = std::move(to_node_id);
    e.to_pin_id = std::move(to_pin_id);
    e.kind = kind;
    return e;
}

PinType pin_type(std::string id, std::string schema_id) {
    PinType type;
    type.id = std::move(id);
    type.schema_id = std::move(schema_id);
    type.contract_version = 1;
    type.coordinate_frame = "world";
    return type;
}

TypeRegistry generic_type_registry() {
    TypeRegistry registry;
    auto add = [&](std::string id, std::string schema) {
        REQUIRE(registry.register_type(pin_type(std::move(id), std::move(schema))).ok());
    };
    add("pipeline.InputState", "InputState");
    add("pipeline.ConfigState", "ConfigState");
    add("pipeline.ComputeResult.primary", "ComputeResult");
    add("pipeline.ComputeResult.alternate", "AlternateComputeResult");
    add("pipeline.ComputeResult.required", "ComputeResult");
    add("pipeline.AuxiliaryA", "AuxiliaryA");
    add("pipeline.AuxiliaryA.required", "AuxiliaryA");
    add("pipeline.AuxiliaryB", "AuxiliaryB");
    add("pipeline.AuxiliaryB.required", "AuxiliaryB");
    add("pipeline.RuntimeState", "RuntimeState");
    add("pipeline.RuntimeState.required", "RuntimeState");
    add("pipeline.StreamFrame", "StreamFrame");
    add("pipeline.StreamFrame.required", "StreamFrame");
    add("pipeline.ProcessedResult", "ProcessedResult");
    add("pipeline.ProcessedResult.required", "ProcessedResult");
    add("pipeline.RuntimeState.incompatible", "IncompatibleRuntimeState");
    return registry;
}

Graph full_pipeline_graph() {
    Graph graph;
    graph.id = "generic_pipeline";
    graph.metadata.name = "Generic pipeline";
    graph.metadata.version = 1;

    auto source = node("input_source", "InputSource");
    source.adapter_id = "source_csv_adapter";
    source.dataset_mapping_id = "source_csv_mapping_v1";
    source.input_mode = "offline_file";
    source.outputs.push_back(output_pin("output", "InputState", "pipeline.InputState"));

    auto config = node("config_source", "ConfigSource");
    config.outputs.push_back(output_pin("output", "ConfigState", "pipeline.ConfigState"));

    auto compute = node("compute", "DataCombiner");
    compute.inputs.push_back(input_pin("input", "InputState", "pipeline.InputState"));
    compute.inputs.push_back(input_pin("config", "ConfigState", "pipeline.ConfigState"));
    compute.outputs.push_back(
        output_pin("result", "ComputeResult", "pipeline.ComputeResult.primary"));

    auto auxiliary_a = node("auxiliary_a", "AuxiliaryASource");
    auxiliary_a.outputs.push_back(output_pin("output", "AuxiliaryA", "pipeline.AuxiliaryA"));

    auto auxiliary_b = node("auxiliary_b", "AuxiliaryBSource");
    auxiliary_b.outputs.push_back(output_pin("output", "AuxiliaryB", "pipeline.AuxiliaryB"));

    auto runtime_source = node("runtime_source", "RuntimeSource");
    runtime_source.outputs.push_back(output_pin("output", "RuntimeState", "pipeline.RuntimeState"));

    auto aggregate = node("aggregate", "DataAggregator");
    aggregate.inputs.push_back(
        input_pin("result", "ComputeResult", "pipeline.ComputeResult.required"));
    aggregate.inputs.push_back(
        input_pin("auxiliary_a", "AuxiliaryA", "pipeline.AuxiliaryA.required"));
    aggregate.inputs.push_back(
        input_pin("auxiliary_b", "AuxiliaryB", "pipeline.AuxiliaryB.required"));
    aggregate.inputs.push_back(
        input_pin("runtime_state", "RuntimeState", "pipeline.RuntimeState.required"));
    aggregate.outputs.push_back(output_pin("output", "StreamFrame", "pipeline.StreamFrame"));

    auto processor = node("processor", "ResultProcessor");
    processor.inputs.push_back(input_pin("input", "StreamFrame", "pipeline.StreamFrame.required"));
    processor.outputs.push_back(
        output_pin("output", "ProcessedResult", "pipeline.ProcessedResult"));

    auto writer = node("result_writer", "ResultWriter");
    writer.inputs.push_back(
        input_pin("input", "ProcessedResult", "pipeline.ProcessedResult.required"));

    REQUIRE(graph.add_node(std::move(source)));
    REQUIRE(graph.add_node(std::move(config)));
    REQUIRE(graph.add_node(std::move(compute)));
    REQUIRE(graph.add_node(std::move(auxiliary_a)));
    REQUIRE(graph.add_node(std::move(auxiliary_b)));
    REQUIRE(graph.add_node(std::move(runtime_source)));
    REQUIRE(graph.add_node(std::move(aggregate)));
    REQUIRE(graph.add_node(std::move(processor)));
    REQUIRE(graph.add_node(std::move(writer)));

    REQUIRE(
        graph.add_edge(edge("e_input_to_compute", "input_source", "output", "compute", "input")));
    REQUIRE(graph.add_edge(
        edge("e_config_to_compute", "config_source", "output", "compute", "config")));
    REQUIRE(
        graph.add_edge(edge("e_compute_to_aggregate", "compute", "result", "aggregate", "result")));
    REQUIRE(graph.add_edge(
        edge("e_aux_a_to_aggregate", "auxiliary_a", "output", "aggregate", "auxiliary_a")));
    REQUIRE(graph.add_edge(
        edge("e_aux_b_to_aggregate", "auxiliary_b", "output", "aggregate", "auxiliary_b")));
    REQUIRE(graph.add_edge(
        edge("e_runtime_to_aggregate", "runtime_source", "output", "aggregate", "runtime_state")));
    REQUIRE(graph.add_edge(
        edge("e_aggregate_to_processor", "aggregate", "output", "processor", "input")));
    REQUIRE(graph.add_edge(
        edge("e_processor_to_writer", "processor", "output", "result_writer", "input")));
    return graph;
}

Graph m13_single_edge_graph(std::string source_schema_id, std::string target_schema_id) {
    Graph graph;
    graph.id = "m13_contract_graph";
    graph.metadata.name = "M13 contract graph";
    graph.metadata.version = 1;

    auto producer = node("producer", "PayloadProducer");
    producer.outputs.push_back(output_pin("out", std::move(source_schema_id), "m13.any"));

    auto consumer = node("consumer", "PayloadConsumer");
    consumer.inputs.push_back(input_pin("in", std::move(target_schema_id), "m13.any"));

    REQUIRE(graph.add_node(std::move(producer)));
    REQUIRE(graph.add_node(std::move(consumer)));
    REQUIRE(graph.add_edge(edge("e_payload", "producer", "out", "consumer", "in")));
    return graph;
}

contracts::PayloadSchema m13_schema(std::string schema_id,
                                    std::vector<contracts::FieldSchema> fields) {
    contracts::PayloadSchema schema;
    schema.schema_id = std::move(schema_id);
    schema.schema_version = "1.0.0";
    schema.fields = std::move(fields);
    return schema;
}

contracts::FieldSchema m13_field(std::string id, contracts::PayloadValueType type,
                                 bool required = true) {
    contracts::FieldSchema field;
    field.id = std::move(id);
    field.type = type;
    field.required = required;
    return field;
}

contracts::PayloadSchema tensor_grid_schema() {
    return m13_schema("vendor.compute.tensor_grid.v1",
                      {
                          m13_field("tensor_grid", contracts::PayloadValueType::kTensorFloat64),
                          m13_field("sample_rate_hz", contracts::PayloadValueType::kFloat64, false),
                      });
}

contracts::PayloadSchema detector_payload_schema() {
    return m13_schema("vendor.detector.input.v1",
                      {
                          m13_field("tensor_samples", contracts::PayloadValueType::kTensorFloat64),
                          m13_field("sample_rate_hz", contracts::PayloadValueType::kFloat64),
                      });
}

CompileOptions m13_options(std::vector<contracts::PayloadSchema> schemas) {
    CompileOptions options;
    options.require_registered_pin_types = false;
    options.enforce_payload_contracts = true;
    options.payload_schemas = std::move(schemas);
    return options;
}

bool has_code(const CompileResult& result, std::string_view code) {
    return std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                       [&](const auto& diagnostic) { return diagnostic.code == code; });
}

const diagnostics::Diagnostic* find_code(const CompileResult& result, std::string_view code) {
    const auto it = std::find_if(result.diagnostics.begin(), result.diagnostics.end(),
                                 [&](const auto& diagnostic) { return diagnostic.code == code; });
    return it == result.diagnostics.end() ? nullptr : &(*it);
}

std::filesystem::path repo_root_from_this_file() {
    auto path = std::filesystem::path(__FILE__);
    for (int i = 0; i < 4; ++i) {
        path = path.parent_path();
    }
    return path.parent_path();
}

std::string read_text_file(const std::filesystem::path& path) {
    std::ifstream file(path);
    REQUIRE(file.good());
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

}  // namespace

TEST_CASE("GraphCompiler: compiles a multi-stage generic data pipeline", "[unit][compiler]") {
    GraphCompiler compiler(generic_type_registry());
    const auto graph = full_pipeline_graph();

    auto result = compiler.compile(graph);

    REQUIRE(result.ok());
    REQUIRE(result.plan.has_value());
    const auto& plan = *result.plan;
    REQUIRE(plan.version == 0);
    REQUIRE(plan.graph_id == graph.id);
    REQUIRE(plan.nodes.size() == 9);
    REQUIRE(plan.edges.size() == 8);
    REQUIRE(plan.topological_order.front() == "input_source");
    REQUIRE(plan.topological_order.back() == "result_writer");
    REQUIRE(plan.nodes.front().adapter_id == "source_csv_adapter");
    REQUIRE(plan.nodes.front().dataset_mapping_id == "source_csv_mapping_v1");
    REQUIRE(plan.nodes.front().input_mode == "offline_file");

    const auto round_trip = ExecutionPlan::from_json(plan.to_json());
    REQUIRE(round_trip == plan);
}

TEST_CASE("GraphCompiler: writes M13 direct payload connection into ExecutionPlan",
          "[unit][compiler][m13]") {
    GraphCompiler compiler;
    const auto graph =
        m13_single_edge_graph("vendor.detector.input.v1", "vendor.detector.input.v1");
    auto options = m13_options({detector_payload_schema()});

    auto result = compiler.compile(graph, options);

    REQUIRE(result.ok());
    REQUIRE(result.connections.size() == 1);
    REQUIRE(result.connections[0].edge_id == "e_payload");
    REQUIRE(result.connections[0].resolution == PlanConnectionResolution::kDirectBinding);
    REQUIRE(result.plan.has_value());
    REQUIRE(result.plan->edges.size() == 1);
    const auto& connection = result.plan->edges[0].connection;
    REQUIRE(connection.resolution == PlanConnectionResolution::kDirectBinding);
    REQUIRE(connection.upstream_schema_id == "vendor.detector.input.v1");
    REQUIRE(connection.downstream_schema_id == "vendor.detector.input.v1");

    const auto round_trip = ExecutionPlan::from_json(result.plan->to_json());
    REQUIRE(round_trip == *result.plan);
}

TEST_CASE("GraphCompiler: writes M13 declarative field binding into ExecutionPlan",
          "[unit][compiler][m13]") {
    GraphCompiler compiler;
    const auto graph =
        m13_single_edge_graph("vendor.compute.tensor_grid.v1", "vendor.detector.input.v1");
    auto options = m13_options({tensor_grid_schema(), detector_payload_schema()});

    contracts::FieldBinding samples;
    samples.target_field = "tensor_samples";
    samples.source = contracts::BindingSource::upstream_field("producer", "tensor_grid");
    contracts::MappingOperation select_receiver;
    select_receiver.kind = contracts::MappingOperationKind::kSelect;
    select_receiver.argument = "sample_index=0";
    samples.mapping.operations.push_back(select_receiver);

    contracts::FieldBinding sample_rate;
    sample_rate.target_field = "sample_rate_hz";
    sample_rate.source = contracts::BindingSource::fixed_value("48000");

    CompileFieldBindingSpec samples_spec;
    samples_spec.edge_id = "e_payload";
    samples_spec.binding = samples;
    CompileFieldBindingSpec rate_spec;
    rate_spec.edge_id = "e_payload";
    rate_spec.binding = sample_rate;
    options.field_bindings = {samples_spec, rate_spec};

    auto result = compiler.compile(graph, options);

    REQUIRE(result.ok());
    REQUIRE(result.connections.size() == 1);
    REQUIRE(result.connections[0].resolution == PlanConnectionResolution::kDeclarativeMapping);
    const auto& connection = result.plan->edges[0].connection;
    REQUIRE(connection.resolution == PlanConnectionResolution::kDeclarativeMapping);
    REQUIRE(connection.field_bindings.size() == 2);
    REQUIRE(connection.field_bindings[0].target_path.has_value());
    REQUIRE(connection.field_bindings[0].target_path->legacy_dot().value() == "tensor_samples");

    const auto round_trip = ExecutionPlan::from_json(result.plan->to_json());
    REQUIRE(round_trip == *result.plan);
}

TEST_CASE("GraphCompiler: writes M16 edge field bindings into ExecutionPlan",
          "[unit][compiler][m16]") {
    GraphCompiler compiler;
    auto graph = m13_single_edge_graph("vendor.compute.tensor_grid.v1", "vendor.detector.input.v1");
    auto options = m13_options({tensor_grid_schema(), detector_payload_schema()});

    contracts::FieldBinding samples;
    samples.target_field = "tensor_samples";
    samples.source = contracts::BindingSource::upstream_field("producer", "tensor_grid");
    samples.mapping.operations.push_back(contracts::MappingOperation{
        .kind = contracts::MappingOperationKind::kSelect,
        .argument = "sample_index=0",
    });

    contracts::FieldBinding sample_rate;
    sample_rate.target_field = "sample_rate_hz";
    sample_rate.source = contracts::BindingSource::fixed_value("48000");

    graph.edges[0].field_bindings = {samples, sample_rate};

    auto result = compiler.compile(graph, options);

    REQUIRE(result.ok());
    REQUIRE(result.connections.size() == 1);
    REQUIRE(result.connections[0].resolution == PlanConnectionResolution::kDeclarativeMapping);
    REQUIRE(result.plan.has_value());
    const auto& connection = result.plan->edges[0].connection;
    REQUIRE(connection.resolution == PlanConnectionResolution::kDeclarativeMapping);
    REQUIRE(connection.field_bindings.size() == 2);
    REQUIRE(connection.field_bindings[0].target_path.has_value());
    REQUIRE(connection.field_bindings[0].target_path->legacy_dot().value() == "tensor_samples");
    REQUIRE(connection.field_bindings[1].source.type == contracts::BindingSourceType::kFixedValue);
}

TEST_CASE("GraphCompiler: rejects M16 mapping declared on edge and CompileOptions",
          "[unit][compiler][m16][defensive]") {
    GraphCompiler compiler;
    auto graph = m13_single_edge_graph("vendor.compute.tensor_grid.v1", "vendor.detector.input.v1");
    auto options = m13_options({tensor_grid_schema(), detector_payload_schema()});

    contracts::FieldBinding samples;
    samples.target_field = "tensor_samples";
    samples.source = contracts::BindingSource::upstream_field("producer", "tensor_grid");
    graph.edges[0].field_bindings.push_back(samples);

    CompileFieldBindingSpec spec;
    spec.edge_id = "e_payload";
    spec.binding = samples;
    options.field_bindings.push_back(std::move(spec));

    auto result = compiler.compile(graph, options);

    REQUIRE_FALSE(result.ok());
    REQUIRE(has_code(result, "OO-COMPILER-MAPPING-001"));
}

TEST_CASE("GraphCompiler: rejects deferred M16 mapping operations from edge bindings",
          "[unit][compiler][m16][defensive]") {
    const std::vector<contracts::MappingOperationKind> deferred = {
        contracts::MappingOperationKind::kUnitConvert, contracts::MappingOperationKind::kSlice,
        contracts::MappingOperationKind::kReshape,     contracts::MappingOperationKind::kMerge,
        contracts::MappingOperationKind::kSplit,
    };

    for (const auto kind : deferred) {
        GraphCompiler compiler;
        auto graph =
            m13_single_edge_graph("vendor.compute.tensor_grid.v1", "vendor.detector.input.v1");
        auto options = m13_options({tensor_grid_schema(), detector_payload_schema()});

        contracts::FieldBinding samples;
        samples.target_field = "tensor_samples";
        samples.source = contracts::BindingSource::upstream_field("producer", "tensor_grid");
        samples.mapping.operations.push_back(contracts::MappingOperation{
            .kind = kind,
            .argument = "deferred",
        });

        contracts::FieldBinding sample_rate;
        sample_rate.target_field = "sample_rate_hz";
        sample_rate.source = contracts::BindingSource::fixed_value("48000");
        graph.edges[0].field_bindings = {samples, sample_rate};

        auto result = compiler.compile(graph, options);

        REQUIRE_FALSE(result.ok());
        REQUIRE(has_code(result, "OO-CONTRACT-MAPPING-002"));
    }
}

TEST_CASE("GraphCompiler: writes M13 adapter choice into ExecutionPlan", "[unit][compiler][m13]") {
    GraphCompiler compiler;
    const auto graph =
        m13_single_edge_graph("vendor.compute.tensor_grid.v1", "vendor.detector.input.v1");
    auto options = m13_options({tensor_grid_schema(), detector_payload_schema()});
    options.lossy_adapter_confirmed = true;

    contracts::AdapterManifest adapter;
    adapter.adapter_id = "community.tensor_grid_to_samples";
    adapter.version = "1.1.0";
    adapter.input_schema_id = "vendor.compute.tensor_grid.v1";
    adapter.output_schema_id = "vendor.detector.input.v1";
    adapter.lossy = true;
    adapter.requires_confirmation = true;
    options.adapters.push_back(adapter);

    auto result = compiler.compile(graph, options);

    REQUIRE(result.ok());
    REQUIRE(result.connections.size() == 1);
    REQUIRE(result.connections[0].resolution == PlanConnectionResolution::kAdapter);
    REQUIRE(result.connections[0].adapter_id == "community.tensor_grid_to_samples");
    const auto& connection = result.plan->edges[0].connection;
    REQUIRE(connection.resolution == PlanConnectionResolution::kAdapter);
    REQUIRE(connection.adapter_id == "community.tensor_grid_to_samples");
    REQUIRE(connection.adapter_version == "1.1.0");
    REQUIRE(connection.adapter_lossy);
    REQUIRE(connection.adapter_requires_confirmation);

    const auto round_trip = ExecutionPlan::from_json(result.plan->to_json());
    REQUIRE(round_trip == *result.plan);
}

TEST_CASE("GraphCompiler: rejects M13 lossy adapter without explicit confirmation",
          "[unit][compiler][m13][defensive]") {
    GraphCompiler compiler;
    const auto graph =
        m13_single_edge_graph("vendor.compute.tensor_grid.v1", "vendor.detector.input.v1");
    auto options = m13_options({tensor_grid_schema(), detector_payload_schema()});

    contracts::AdapterManifest adapter;
    adapter.adapter_id = "community.lossy.tensor_grid_to_samples";
    adapter.version = "1.0.0";
    adapter.input_schema_id = "vendor.compute.tensor_grid.v1";
    adapter.output_schema_id = "vendor.detector.input.v1";
    adapter.lossy = true;
    adapter.requires_confirmation = true;
    options.adapters.push_back(adapter);

    auto result = compiler.compile(graph, options);

    REQUIRE_FALSE(result.ok());
    REQUIRE_FALSE(result.plan.has_value());
    REQUIRE(result.connections.size() == 1);
    REQUIRE(result.connections[0].resolution == PlanConnectionResolution::kRejected);
    REQUIRE(has_code(result, "OO-COMPILER-CONTRACT-006"));
}

TEST_CASE("GraphCompiler: rejects M13 cross-schema edge without binding or adapter",
          "[unit][compiler][m13][defensive]") {
    GraphCompiler compiler;
    const auto graph =
        m13_single_edge_graph("vendor.compute.tensor_grid.v1", "vendor.detector.input.v1");
    auto options = m13_options({tensor_grid_schema(), detector_payload_schema()});

    auto result = compiler.compile(graph, options);

    REQUIRE_FALSE(result.ok());
    REQUIRE_FALSE(result.plan.has_value());
    REQUIRE(result.connections.size() == 1);
    REQUIRE(result.connections[0].resolution == PlanConnectionResolution::kRejected);
    REQUIRE(has_code(result, "OO-COMPILER-CONTRACT-005"));
}

TEST_CASE("GraphCompiler: rejects M13 edge with unregistered payload schema",
          "[unit][compiler][m13][defensive]") {
    GraphCompiler compiler;
    const auto graph =
        m13_single_edge_graph("vendor.compute.tensor_grid.v1", "vendor.detector.input.v1");
    auto options = m13_options({detector_payload_schema()});

    auto result = compiler.compile(graph, options);

    REQUIRE_FALSE(result.ok());
    REQUIRE_FALSE(result.plan.has_value());
    REQUIRE(has_code(result, "OO-COMPILER-CONTRACT-003"));
}

TEST_CASE("GraphCompiler: preserves control spec in ExecutionPlan", "[unit][compiler][control]") {
    GraphCompiler compiler(generic_type_registry());
    auto graph = full_pipeline_graph();
    auto* control_node = graph.find_node("compute");
    REQUIRE(control_node != nullptr);
    control_node->control.kind = ControlNodeKind::kForEach;
    control_node->control.max_iterations = 8;
    control_node->control.max_elapsed_ms = 5000;
    control_node->control.parameter_pin_id = "source";
    control_node->control.attributes["scan"] = "range_m";

    auto result = compiler.compile(graph);

    REQUIRE(result.ok());
    REQUIRE(result.plan.has_value());
    const auto node_it =
        std::find_if(result.plan->nodes.begin(), result.plan->nodes.end(),
                     [](const PlanNode& candidate) { return candidate.node_id == "compute"; });
    REQUIRE(node_it != result.plan->nodes.end());
    REQUIRE(node_it->control.kind == ControlNodeKind::kForEach);
    REQUIRE(node_it->control.max_iterations == 8);
    REQUIRE(node_it->control.max_elapsed_ms == 5000);
    REQUIRE(node_it->control.parameter_pin_id == "source");
    REQUIRE(node_it->control.attributes.at("scan") == "range_m");

    const auto round_trip = ExecutionPlan::from_json(result.plan->to_json());
    REQUIRE(round_trip == *result.plan);
}

TEST_CASE("GraphCompiler: BlueprintDocument configuration participates in plan identity",
          "[unit][compiler][blueprint_document][cache]") {
    GraphCompiler compiler(generic_type_registry());
    auto left = BlueprintDocument::from_graph(full_pipeline_graph()).value();
    auto right = BlueprintDocument::from_graph(full_pipeline_graph()).value();
    left.node_payloads["input_source"] = nlohmann::json{{"lhs", 1}, {"rhs", 1}};
    right.node_payloads["input_source"] = nlohmann::json{{"lhs", 9}, {"rhs", 1}};
    REQUIRE(left.refresh_content_digest().ok());
    REQUIRE(right.refresh_content_digest().ok());

    auto left_result = compiler.compile(left);
    auto right_result = compiler.compile(right);

    REQUIRE(left_result.ok());
    REQUIRE(right_result.ok());
    REQUIRE(left_result.plan->blueprint_authoring_digest == left.content_digest);
    REQUIRE(right_result.plan->blueprint_authoring_digest == right.content_digest);
    REQUIRE(left_result.plan->blueprint_digest == left.compute_execution_digest().value());
    REQUIRE(right_result.plan->blueprint_digest == right.compute_execution_digest().value());
    REQUIRE(left_result.plan->blueprint_digest != right_result.plan->blueprint_digest);
    const auto left_source =
        std::find_if(left_result.plan->nodes.begin(), left_result.plan->nodes.end(),
                     [](const PlanNode& candidate) { return candidate.node_id == "input_source"; });
    const auto right_source =
        std::find_if(right_result.plan->nodes.begin(), right_result.plan->nodes.end(),
                     [](const PlanNode& candidate) { return candidate.node_id == "input_source"; });
    REQUIRE(left_source != left_result.plan->nodes.end());
    REQUIRE(right_source != right_result.plan->nodes.end());
    REQUIRE_FALSE(left_source->configuration_digest.empty());
    REQUIRE(left_source->configuration_digest != right_source->configuration_digest);
    REQUIRE(ExecutionPlan::from_json(left_result.plan->to_json()) == *left_result.plan);

    auto layout_only = left;
    auto* layout_node = layout_only.graph.find_node("input_source");
    REQUIRE(layout_node != nullptr);
    layout_node->metadata.position_x = 999.0;
    layout_node->metadata.comment = "Studio layout";
    REQUIRE(layout_only.refresh_content_digest().ok());
    layout_only.revision = left.revision + 1U;
    auto layout_result = compiler.compile(layout_only);
    REQUIRE(layout_result.ok());
    REQUIRE(layout_result.plan->blueprint_authoring_digest !=
            left_result.plan->blueprint_authoring_digest);
    REQUIRE(layout_result.plan->blueprint_digest == left_result.plan->blueprint_digest);
    const auto layout_source =
        std::find_if(layout_result.plan->nodes.begin(), layout_result.plan->nodes.end(),
                     [](const PlanNode& candidate) { return candidate.node_id == "input_source"; });
    REQUIRE(layout_source != layout_result.plan->nodes.end());
    REQUIRE(layout_source->configuration_digest == left_source->configuration_digest);
    REQUIRE(cache::fingerprint_execution_plan(*layout_result.plan).value() ==
            cache::fingerprint_execution_plan(*left_result.plan).value());
}

TEST_CASE("GraphCompiler: BlueprintDocument payload satisfies unbound required fields",
          "[unit][compiler][blueprint_document][contracts]") {
    GraphCompiler compiler;
    auto graph = m13_single_edge_graph("vendor.compute.tensor_grid.v1", "vendor.detector.input.v1");
    contracts::FieldBinding samples;
    samples.target_field = "tensor_samples";
    samples.source = contracts::BindingSource::upstream_field("producer", "tensor_grid");
    graph.edges[0].field_bindings = {samples};

    auto document = BlueprintDocument::from_graph(std::move(graph)).value();
    document.node_payloads["consumer"] = nlohmann::json{{"sample_rate_hz", 48000.0}};
    REQUIRE(document.refresh_content_digest().ok());
    auto options = m13_options({tensor_grid_schema(), detector_payload_schema()});

    const auto result = compiler.compile(document, options);

    REQUIRE(result.ok());
    REQUIRE(result.plan.has_value());
    REQUIRE(result.plan->edges[0].connection.resolution ==
            PlanConnectionResolution::kDeclarativeMapping);
}

TEST_CASE("GraphCompiler: rejects unbounded while control node",
          "[unit][compiler][control][defensive]") {
    GraphCompiler compiler(generic_type_registry());
    auto graph = full_pipeline_graph();
    auto* control_node = graph.find_node("compute");
    REQUIRE(control_node != nullptr);
    control_node->control.kind = ControlNodeKind::kWhile;
    control_node->control.max_iterations = 0;
    control_node->control.max_elapsed_ms = 0;

    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    const auto* diagnostic = find_code(result, "OO-COMPILER-CONTROL-002");
    REQUIRE(diagnostic != nullptr);
    REQUIRE(diagnostic->node_id == "compute");
    REQUIRE(diagnostic->field_path.find("control") != std::string::npos);
}

TEST_CASE("GraphCompiler: rejects subworkflow control without subworkflow id",
          "[unit][compiler][control][defensive]") {
    GraphCompiler compiler(generic_type_registry());
    auto graph = full_pipeline_graph();
    auto* control_node = graph.find_node("aggregate");
    REQUIRE(control_node != nullptr);
    control_node->control.kind = ControlNodeKind::kSubWorkflow;
    control_node->control.subworkflow_id.clear();
    control_node->control.max_iterations = 1;

    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    const auto* diagnostic = find_code(result, "OO-COMPILER-CONTROL-003");
    REQUIRE(diagnostic != nullptr);
    REQUIRE(diagnostic->node_id == "aggregate");
    REQUIRE(diagnostic->field_path.find("subworkflow_id") != std::string::npos);
}

TEST_CASE("GraphCompiler: rejects data and exec cycles before plan emission", "[unit][compiler]") {
    Graph graph;
    graph.id = "cyclic_control";
    auto a = node("a", "ControlA");
    a.outputs.push_back(exec_pin("out", PinDirection::kOutput));
    a.inputs.push_back(exec_pin("in", PinDirection::kInput));
    auto b = node("b", "ControlB");
    b.outputs.push_back(exec_pin("out", PinDirection::kOutput));
    b.inputs.push_back(exec_pin("in", PinDirection::kInput));
    REQUIRE(graph.add_node(std::move(a)));
    REQUIRE(graph.add_node(std::move(b)));
    REQUIRE(graph.add_edge(edge("a_to_b", "a", "out", "b", "in", EdgeKind::kExec)));
    REQUIRE(graph.add_edge(edge("b_to_a", "b", "out", "a", "in", EdgeKind::kExec)));

    GraphCompiler compiler(generic_type_registry());
    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    REQUIRE_FALSE(result.plan.has_value());
    REQUIRE(has_code(result, "OO-COMPILER-GRAPH-004"));
}

TEST_CASE("GraphCompiler: rejects external file inputs without adapter and mapping",
          "[unit][compiler]") {
    GraphCompiler compiler(generic_type_registry());
    auto graph = full_pipeline_graph();
    auto* source = graph.find_node("input_source");
    REQUIRE(source != nullptr);
    source->adapter_id.clear();
    source->dataset_mapping_id.clear();

    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    REQUIRE(has_code(result, "OO-COMPILER-ADAPTER-001"));
    REQUIRE(has_code(result, "OO-COMPILER-ADAPTER-002"));
}

TEST_CASE("GraphCompiler: rejects TCP sources connected to non-streaming targets",
          "[unit][compiler]") {
    GraphCompiler compiler(generic_type_registry());
    auto graph = full_pipeline_graph();
    auto* source = graph.find_node("input_source");
    REQUIRE(source != nullptr);
    source->input_mode = "tcp";
    source->streaming_mode = "output";

    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    const auto* diagnostic = find_code(result, "OO-COMPILER-STREAM-002");
    REQUIRE(diagnostic != nullptr);
    REQUIRE(diagnostic->node_id == "compute");
    REQUIRE(diagnostic->pin_id == "input");
}

TEST_CASE("GraphCompiler: reports unregistered graph pin type with UI context",
          "[unit][compiler]") {
    GraphCompiler compiler(generic_type_registry());
    auto graph = full_pipeline_graph();
    auto* pin = graph.find_pin("auxiliary_a", "output");
    REQUIRE(pin != nullptr);
    pin->type_id = "pipeline.AuxiliaryA.unregistered";

    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    const auto* diagnostic = find_code(result, "OO-TYPES-REG-002");
    REQUIRE(diagnostic != nullptr);
    REQUIRE(diagnostic->node_id == "aggregate");
    REQUIRE(diagnostic->pin_id == "auxiliary_a");
}

TEST_CASE("GraphCompiler: preserves blueprint validation diagnostics", "[unit][compiler]") {
    GraphCompiler compiler(generic_type_registry());
    auto graph = full_pipeline_graph();
    graph.id.clear();

    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    REQUIRE_FALSE(result.plan.has_value());
    REQUIRE(has_code(result, "OO-BLUEPRINT-GRAPH-001"));
}

TEST_CASE("GraphCompiler: compiles the checked-in generic pipeline example", "[unit][compiler]") {
    const auto repo_root = repo_root_from_this_file();
    const auto manifest_path = repo_root / "examples" / "manifests" / "pipeline_mock_manifest.json";
    const auto workflow_path = repo_root / "examples" / "workflows" / "pipeline_mock_workflow.json";

    auto manifest = plugin::PluginManifest::from_json(read_text_file(manifest_path));
    plugin::PluginManifestValidator validator;
    auto manifest_result = validator.validate(manifest);
    REQUIRE(manifest_result.ok());

    auto graph = Graph::from_json(read_text_file(workflow_path));
    REQUIRE(graph.validate().ok());
    for (const auto& graph_node : graph.nodes) {
        REQUIRE(manifest.find_node(graph_node.manifest_node_id) != nullptr);
    }

    GraphCompiler compiler(generic_type_registry());
    auto result = compiler.compile(graph);

    REQUIRE(result.ok());
    REQUIRE(result.plan.has_value());
    const auto& plan = *result.plan;
    REQUIRE(plan.nodes.size() == 3);
    REQUIRE(plan.edges.size() == 2);
    REQUIRE(plan.nodes.front().input_mode == "offline_file");
    REQUIRE(plan.nodes.front().adapter_id == "file_input_adapter");
    REQUIRE(plan.nodes.front().dataset_mapping_id == "input_mapping_v1");
    REQUIRE(plan.topological_order.front() == "input_source");
    REQUIRE(plan.topological_order.back() == "result_writer");

    const auto round_trip = ExecutionPlan::from_json(plan.to_json());
    REQUIRE(round_trip == plan);
}

TEST_CASE(
    "GraphCompiler edit validation accepts unfinished inputs and control while retaining schema "
    "checks",
    "[unit][compiler][edit]") {
    GraphCompiler compiler;
    auto graph = m13_single_edge_graph("number.schema", "number.schema");
    auto options = m13_options(
        {m13_schema("number.schema", {m13_field("value", contracts::PayloadValueType::kInt64)})});
    REQUIRE(compiler.validate_edit(graph, options).empty());
    graph.edges.clear();
    CHECK(compiler.validate_edit(graph, options).empty());
    CHECK_FALSE(compiler.compile(graph, options).ok());
    graph.execution_model = GraphExecutionModel::kHybridToken;
    for (auto& item : graph.nodes) item.activation_mode = NodeActivationMode::kPureData;
    CHECK(compiler.validate_edit(graph, options).empty());
    CHECK_FALSE(compiler.compile(graph, options).ok());
    graph.nodes.back().inputs.front().schema_id.clear();
    const auto invalid = compiler.validate_edit(graph, options);
    REQUIRE_FALSE(invalid.empty());
    CHECK(invalid.front().node_id == "consumer");
    CHECK(invalid.front().pin_id == "in");
}

TEST_CASE("GraphCompiler edit validation uses registered conversions and the same schema adapter",
          "[unit][compiler][edit][adapter]") {
    auto graph = m13_single_edge_graph("source.schema", "target.schema");
    graph.nodes[0].outputs[0].type_id = "source.type";
    graph.nodes[1].inputs[0].type_id = "target.type";
    TypeRegistry registry;
    REQUIRE(registry.register_type(pin_type("source.type", "source.schema")).ok());
    REQUIRE(registry.register_type(pin_type("target.type", "target.schema")).ok());
    auto options = m13_options(
        {m13_schema("source.schema", {m13_field("value", contracts::PayloadValueType::kInt64)}),
         m13_schema("target.schema", {m13_field("value", contracts::PayloadValueType::kInt64)})});
    options.require_registered_pin_types = true;
    GraphCompiler compiler(registry);
    REQUIRE_FALSE(compiler.validate_edit(graph, options).empty());
    REQUIRE_FALSE(compiler.compile(graph, options).ok());
    ConversionRule conversion;
    conversion.id = "convert";
    conversion.from_type_id = "source.type";
    conversion.to_type_id = "target.type";
    conversion.conversion_node_manifest_id = "convert";
    conversion.explicit_node_required = false;
    REQUIRE(registry.register_conversion(conversion));
    compiler.set_type_registry(registry);
    graph.nodes[1].inputs[0].adapter_id = "convert";
    contracts::AdapterManifest adapter;
    adapter.adapter_id = "convert";
    adapter.version = "1.0.0";
    adapter.input_schema_id = "source.schema";
    adapter.output_schema_id = "target.schema";
    options.adapters = {adapter};
    const auto valid = compiler.validate_edit(graph, options);
    CAPTURE(valid.empty() ? std::string{} : valid.front().message);
    REQUIRE(valid.empty());
    REQUIRE(compiler.compile(graph, options).ok());
    options.adapters.front().lossy = true;
    options.adapters.front().requires_confirmation = true;
    CHECK_FALSE(compiler.validate_edit(graph, options).empty());
    options.lossy_adapter_confirmed = true;
    CHECK(compiler.validate_edit(graph, options).empty());
    graph.edges[0].to_pin_id = "missing";
    const auto invalid = compiler.validate_edit(graph, options);
    REQUIRE_FALSE(invalid.empty());
    CHECK(invalid.front().node_id == "consumer");
    CHECK(invalid.front().pin_id == "missing");
}

TEST_CASE(
    "GraphCompiler edit mappings reject false source identities and duplicate field producers",
    "[unit][compiler][edit][mapping]") {
    auto graph = m13_single_edge_graph("same.schema", "same.schema");
    auto options = m13_options(
        {m13_schema("same.schema", {m13_field("value", contracts::PayloadValueType::kInt64)})});
    contracts::FieldBinding binding;
    binding.target_field = "value";
    binding.source = contracts::BindingSource::upstream_field("producer", "value");
    graph.edges.front().field_bindings = {binding};
    GraphCompiler compiler;
    CHECK(compiler.validate_edit(graph, options).empty());
    const auto valid = compiler.compile(graph, options);
    REQUIRE(valid.ok());
    CHECK(valid.plan->edges.front().connection.resolution ==
          PlanConnectionResolution::kDeclarativeMapping);
    graph.edges.front().field_bindings.front().source.node_id = "outside_asset";
    CHECK_FALSE(compiler.validate_edit(graph, options).empty());
    graph.edges.front().field_bindings = {binding};
    auto second = graph.edges.front();
    second.id = "duplicate-field";
    graph.edges.push_back(second);
    CHECK_FALSE(compiler.validate_edit(graph, options).empty());
    graph.edges.pop_back();
    options.field_bindings.push_back({graph.edges.front().id, binding});
    CHECK_FALSE(compiler.validate_edit(graph, options).empty());
}

TEST_CASE("Compiler resource admission rejects graphs before expensive analysis",
          "[compiler][performance]") {
    Graph graph;
    graph.id = "budget";
    graph.nodes.resize(3);
    for (std::size_t i = 0; i < graph.nodes.size(); ++i) graph.nodes[i].id = std::to_string(i);
    CompileOptions options;
    options.max_nodes = 2;
    auto result = GraphCompiler{}.compile(graph, options);
    REQUIRE_FALSE(result.plan.has_value());
    REQUIRE(result.diagnostics.front().code == "OO-COMPILER-BUDGET");
    openocean::concurrency::CancellationTokenSource cancellation;
    cancellation.cancel();
    options.max_nodes = 10;
    options.cancellation = cancellation.token();
    result = GraphCompiler{}.compile(graph, options);
    REQUIRE_FALSE(result.plan.has_value());
    REQUIRE(result.diagnostics.front().message.find("cancelled") != std::string::npos);
}

TEST_CASE("Compiler bounds port indexes independently of node count", "[compiler][performance]") {
    Graph graph;
    graph.id = "port-budget";
    Node node;
    node.id = "producer";
    node.manifest_node_id = "producer";
    for (int i = 0; i < 16; ++i)
        node.outputs.push_back(output_pin("out" + std::to_string(i), "schema", "number"));
    REQUIRE(graph.add_node(std::move(node)));
    CompileOptions options;
    options.max_analysis_bytes = 4096;
    options.require_registered_pin_types = false;
    options.require_external_input_adapters = false;
    const auto result = GraphCompiler().compile(graph, options);
    REQUIRE_FALSE(result.ok());
    REQUIRE(std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "OO-COMPILER-BUDGET"; }));
}
