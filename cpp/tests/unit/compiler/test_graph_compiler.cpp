#include "openocean/compiler/graph_compiler.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/contracts/adapter_contract.hpp"
#include "openocean/contracts/field_binding.hpp"
#include "openocean/contracts/payload_schema.hpp"
#include "openocean/plugin/manifest.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>

using namespace openocean;
using namespace openocean::blueprint;
using namespace openocean::compiler;
using namespace openocean::core;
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
    n.plugin_id = "openocean.mock.sonar";
    n.contract_version = 1;
    return n;
}

Edge edge(std::string id,
          std::string from_node_id,
          std::string from_pin_id,
          std::string to_node_id,
          std::string to_pin_id,
          EdgeKind kind = EdgeKind::kData) {
    Edge e;
    e.id = std::move(id);
    e.from_node_id = std::move(from_node_id);
    e.from_pin_id = std::move(from_pin_id);
    e.to_node_id = std::move(to_node_id);
    e.to_pin_id = std::move(to_pin_id);
    e.kind = kind;
    return e;
}

PinType pin_type(std::string id,
                 std::string schema_id,
                 DomainRole role,
                 Capability provided = Capability::kNone,
                 Capability required = Capability::kNone) {
    PinType type;
    type.id = std::move(id);
    type.schema_id = std::move(schema_id);
    type.contract_version = 1;
    type.role = role;
    type.provided_capabilities = provided;
    type.required_capabilities = required;
    type.coordinate_frame = "ENU";
    return type;
}

TypeRegistry sonar_type_registry() {
    TypeRegistry registry;
    auto add = [&](PinType type) {
        auto result = registry.register_type(std::move(type));
        REQUIRE(result.ok());
    };

    add(pin_type("acoustics.SourceState", "SourceState", DomainRole::kSource));
    add(pin_type("acoustics.EnvironmentState", "EnvironmentState", DomainRole::kEnvironment));

    auto impulse = pin_type("acoustics.PropagationProduct.impulse_response",
                            "PropagationProduct",
                            DomainRole::kPropagation,
                            Capability::kArrivals | Capability::kImpulseResponse |
                                Capability::kCoherentPressure | Capability::kTransmissionLoss);
    impulse.propagation_product = PropagationProductType::kImpulseResponse;
    impulse.coherence = CoherenceMode::kCoherent;
    add(std::move(impulse));

    auto pressure = pin_type("acoustics.PropagationProduct.pressure_field",
                             "PropagationProduct",
                             DomainRole::kPropagation,
                             Capability::kCoherentPressure | Capability::kParticleVelocity);
    pressure.propagation_product = PropagationProductType::kPressureField;
    pressure.coherence = CoherenceMode::kCoherent;
    add(std::move(pressure));

    auto synth_prop = pin_type("synthesis.PropagationProduct.requires_impulse_response",
                               "PropagationProduct",
                               DomainRole::kSynthesis,
                               Capability::kNone,
                               Capability::kImpulseResponse);
    synth_prop.propagation_product = PropagationProductType::kImpulseResponse;
    synth_prop.coherence = CoherenceMode::kCoherent;
    add(std::move(synth_prop));

    add(pin_type("acoustics.NoiseField.ambient", "NoiseField", DomainRole::kNoise,
                 Capability::kNoiseField));
    add(pin_type("synthesis.NoiseField.required", "NoiseField", DomainRole::kSynthesis,
                 Capability::kNone, Capability::kNoiseField));
    add(pin_type("acoustics.ReverberationField.boundary", "ReverberationField",
                 DomainRole::kReverberation, Capability::kReverberationField));
    add(pin_type("synthesis.ReverberationField.required", "ReverberationField",
                 DomainRole::kSynthesis, Capability::kNone, Capability::kReverberationField));
    add(pin_type("acoustics.ReceiverState", "ReceiverState", DomainRole::kReceiver));
    add(pin_type("synthesis.ReceiverState.required", "ReceiverState", DomainRole::kSynthesis));

    auto array = pin_type("signal.ArrayTimeSeries", "ArrayTimeSeries", DomainRole::kSynthesis,
                          Capability::kArrayTimeSeries);
    array.has_signal_domain = true;
    array.signal_domain = SignalDomain::kTimeDomain;
    array.sampling.sample_rate_hz = 48000.0;
    add(std::move(array));

    auto processing_array = pin_type("processing.ArrayTimeSeries.required", "ArrayTimeSeries",
                                     DomainRole::kProcessing, Capability::kNone,
                                     Capability::kArrayTimeSeries);
    processing_array.has_signal_domain = true;
    processing_array.signal_domain = SignalDomain::kTimeDomain;
    processing_array.sampling.sample_rate_hz = 48000.0;
    add(std::move(processing_array));

    add(pin_type("signal.ProcessingResult.doa", "ProcessingResult", DomainRole::kProcessing,
                 Capability::kDOAEstimate));
    add(pin_type("sink.ProcessingResult.required", "ProcessingResult", DomainRole::kDataSink,
                 Capability::kNone, Capability::kDOAEstimate));

    add(pin_type("acoustics.ReceiverState.mislabeled_dt", "ReceiverState", DomainRole::kDetection));
    return registry;
}

Graph full_sonar_graph() {
    Graph graph;
    graph.id = "passive_sonar_minimal_chain";
    graph.metadata.name = "Passive sonar minimal chain";
    graph.metadata.version = 1;

    auto source = node("manual_source", "ManualSource");
    source.adapter_id = "source_csv_adapter";
    source.dataset_mapping_id = "source_csv_mapping_v1";
    source.input_mode = "offline_file";
    source.outputs.push_back(output_pin("source", "SourceState", "acoustics.SourceState"));

    auto environment = node("static_environment", "StaticEnvironment");
    environment.outputs.push_back(output_pin("environment", "EnvironmentState", "acoustics.EnvironmentState"));

    auto propagation = node("ray_propagation", "RayPropagationMock");
    propagation.inputs.push_back(input_pin("source", "SourceState", "acoustics.SourceState"));
    propagation.inputs.push_back(input_pin("environment", "EnvironmentState", "acoustics.EnvironmentState"));
    propagation.outputs.push_back(output_pin("propagation_product", "PropagationProduct",
                                             "acoustics.PropagationProduct.impulse_response"));

    auto noise = node("ambient_noise", "AmbientNoiseMock");
    noise.outputs.push_back(output_pin("noise_field", "NoiseField", "acoustics.NoiseField.ambient"));

    auto reverberation = node("boundary_reverberation", "BoundaryReverberationMock");
    reverberation.outputs.push_back(output_pin("reverberation_field", "ReverberationField",
                                               "acoustics.ReverberationField.boundary"));

    auto receiver = node("towed_array_receiver", "TowedArrayReceiver");
    receiver.outputs.push_back(output_pin("receiver", "ReceiverState", "acoustics.ReceiverState"));

    auto synthesis = node("time_domain_synthesizer", "TimeDomainImpulseSynthesizer");
    synthesis.inputs.push_back(input_pin("propagation_product", "PropagationProduct",
                                         "synthesis.PropagationProduct.requires_impulse_response"));
    synthesis.inputs.push_back(input_pin("noise_field", "NoiseField", "synthesis.NoiseField.required"));
    synthesis.inputs.push_back(input_pin("reverberation_field", "ReverberationField",
                                         "synthesis.ReverberationField.required"));
    synthesis.inputs.push_back(input_pin("receiver", "ReceiverState", "synthesis.ReceiverState.required"));
    synthesis.outputs.push_back(output_pin("array_timeseries", "ArrayTimeSeries", "signal.ArrayTimeSeries"));

    auto beamformer = node("beamformer", "Beamformer");
    beamformer.inputs.push_back(input_pin("array_timeseries", "ArrayTimeSeries",
                                          "processing.ArrayTimeSeries.required"));
    beamformer.outputs.push_back(output_pin("doa_estimate", "ProcessingResult", "signal.ProcessingResult.doa"));

    auto writer = node("result_writer", "ResultWriter");
    writer.inputs.push_back(input_pin("processing_result", "ProcessingResult", "sink.ProcessingResult.required"));

    REQUIRE(graph.add_node(std::move(source)));
    REQUIRE(graph.add_node(std::move(environment)));
    REQUIRE(graph.add_node(std::move(propagation)));
    REQUIRE(graph.add_node(std::move(noise)));
    REQUIRE(graph.add_node(std::move(reverberation)));
    REQUIRE(graph.add_node(std::move(receiver)));
    REQUIRE(graph.add_node(std::move(synthesis)));
    REQUIRE(graph.add_node(std::move(beamformer)));
    REQUIRE(graph.add_node(std::move(writer)));

    REQUIRE(graph.add_edge(edge("e_source_to_prop", "manual_source", "source", "ray_propagation", "source")));
    REQUIRE(graph.add_edge(edge("e_env_to_prop", "static_environment", "environment",
                                "ray_propagation", "environment")));
    REQUIRE(graph.add_edge(edge("e_prop_to_synth", "ray_propagation", "propagation_product",
                                "time_domain_synthesizer", "propagation_product")));
    REQUIRE(graph.add_edge(edge("e_noise_to_synth", "ambient_noise", "noise_field",
                                "time_domain_synthesizer", "noise_field")));
    REQUIRE(graph.add_edge(edge("e_reverb_to_synth", "boundary_reverberation", "reverberation_field",
                                "time_domain_synthesizer", "reverberation_field")));
    REQUIRE(graph.add_edge(edge("e_receiver_to_synth", "towed_array_receiver", "receiver",
                                "time_domain_synthesizer", "receiver")));
    REQUIRE(graph.add_edge(edge("e_synth_to_beamformer", "time_domain_synthesizer", "array_timeseries",
                                "beamformer", "array_timeseries")));
    REQUIRE(graph.add_edge(edge("e_beamformer_to_writer", "beamformer", "doa_estimate",
                                "result_writer", "processing_result")));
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

contracts::PayloadSchema m13_schema(std::string schema_id, std::vector<contracts::FieldSchema> fields) {
    contracts::PayloadSchema schema;
    schema.schema_id = std::move(schema_id);
    schema.schema_version = "1.0.0";
    schema.fields = std::move(fields);
    return schema;
}

contracts::FieldSchema m13_field(std::string id,
                                 contracts::PayloadValueType type,
                                 bool required = true) {
    contracts::FieldSchema field;
    field.id = std::move(id);
    field.type = type;
    field.required = required;
    return field;
}

contracts::PayloadSchema pressure_grid_schema() {
    return m13_schema("vendor.pe.pressure_grid.v1", {
        m13_field("pressure_grid", contracts::PayloadValueType::kTensorFloat64),
        m13_field("sample_rate_hz", contracts::PayloadValueType::kFloat64, false),
    });
}

contracts::PayloadSchema detector_payload_schema() {
    return m13_schema("vendor.detector.input.v1", {
        m13_field("pressure_samples", contracts::PayloadValueType::kTensorFloat64),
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
    return std::any_of(result.diagnostics.begin(), result.diagnostics.end(), [&](const auto& diagnostic) {
        return diagnostic.code == code;
    });
}

const diagnostics::Diagnostic* find_code(const CompileResult& result, std::string_view code) {
    const auto it = std::find_if(result.diagnostics.begin(), result.diagnostics.end(), [&](const auto& diagnostic) {
        return diagnostic.code == code;
    });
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

TEST_CASE("GraphCompiler: compiles the full passive-sonar contract chain", "[unit][compiler]") {
    GraphCompiler compiler(sonar_type_registry());
    const auto graph = full_sonar_graph();

    auto result = compiler.compile(graph);

    REQUIRE(result.ok());
    REQUIRE(result.plan.has_value());
    const auto& plan = *result.plan;
    REQUIRE(plan.version == 0);
    REQUIRE(plan.graph_id == graph.id);
    REQUIRE(plan.nodes.size() == 9);
    REQUIRE(plan.edges.size() == 8);
    REQUIRE(plan.topological_order.front() == "manual_source");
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
    const auto graph = m13_single_edge_graph("vendor.detector.input.v1",
                                             "vendor.detector.input.v1");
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
    const auto graph = m13_single_edge_graph("vendor.pe.pressure_grid.v1",
                                             "vendor.detector.input.v1");
    auto options = m13_options({pressure_grid_schema(), detector_payload_schema()});

    contracts::FieldBinding samples;
    samples.target_field = "pressure_samples";
    samples.source = contracts::BindingSource::upstream_field("producer", "pressure_grid");
    contracts::MappingOperation select_receiver;
    select_receiver.kind = contracts::MappingOperationKind::kSelect;
    select_receiver.argument = "receiver_index=0";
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
    REQUIRE(connection.field_bindings[0].target_field == "pressure_samples");

    const auto round_trip = ExecutionPlan::from_json(result.plan->to_json());
    REQUIRE(round_trip == *result.plan);
}

TEST_CASE("GraphCompiler: writes M16 edge field bindings into ExecutionPlan",
          "[unit][compiler][m16]") {
    GraphCompiler compiler;
    auto graph = m13_single_edge_graph("vendor.pe.pressure_grid.v1",
                                       "vendor.detector.input.v1");
    auto options = m13_options({pressure_grid_schema(), detector_payload_schema()});

    contracts::FieldBinding samples;
    samples.target_field = "pressure_samples";
    samples.source = contracts::BindingSource::upstream_field("producer", "pressure_grid");
    samples.mapping.operations.push_back(contracts::MappingOperation{
        .kind = contracts::MappingOperationKind::kSelect,
        .argument = "receiver_index=0",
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
    REQUIRE(connection.field_bindings[0].target_field == "pressure_samples");
    REQUIRE(connection.field_bindings[1].source.type == contracts::BindingSourceType::kFixedValue);
}

TEST_CASE("GraphCompiler: rejects M16 mapping declared on edge and CompileOptions",
          "[unit][compiler][m16][defensive]") {
    GraphCompiler compiler;
    auto graph = m13_single_edge_graph("vendor.pe.pressure_grid.v1",
                                       "vendor.detector.input.v1");
    auto options = m13_options({pressure_grid_schema(), detector_payload_schema()});

    contracts::FieldBinding samples;
    samples.target_field = "pressure_samples";
    samples.source = contracts::BindingSource::upstream_field("producer", "pressure_grid");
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
        contracts::MappingOperationKind::kUnitConvert,
        contracts::MappingOperationKind::kSlice,
        contracts::MappingOperationKind::kReshape,
        contracts::MappingOperationKind::kMerge,
        contracts::MappingOperationKind::kSplit,
    };

    for (const auto kind : deferred) {
        GraphCompiler compiler;
        auto graph = m13_single_edge_graph("vendor.pe.pressure_grid.v1",
                                           "vendor.detector.input.v1");
        auto options = m13_options({pressure_grid_schema(), detector_payload_schema()});

        contracts::FieldBinding samples;
        samples.target_field = "pressure_samples";
        samples.source = contracts::BindingSource::upstream_field("producer", "pressure_grid");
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

TEST_CASE("GraphCompiler: writes M13 adapter choice into ExecutionPlan",
          "[unit][compiler][m13]") {
    GraphCompiler compiler;
    const auto graph = m13_single_edge_graph("vendor.pe.pressure_grid.v1",
                                             "vendor.detector.input.v1");
    auto options = m13_options({pressure_grid_schema(), detector_payload_schema()});
    options.lossy_adapter_confirmed = true;

    contracts::AdapterManifest adapter;
    adapter.adapter_id = "community.pressure_grid_to_samples";
    adapter.version = "1.1.0";
    adapter.input_schema_id = "vendor.pe.pressure_grid.v1";
    adapter.output_schema_id = "vendor.detector.input.v1";
    adapter.lossy = true;
    adapter.requires_confirmation = true;
    options.adapters.push_back(adapter);

    auto result = compiler.compile(graph, options);

    REQUIRE(result.ok());
    REQUIRE(result.connections.size() == 1);
    REQUIRE(result.connections[0].resolution == PlanConnectionResolution::kAdapter);
    REQUIRE(result.connections[0].adapter_id == "community.pressure_grid_to_samples");
    const auto& connection = result.plan->edges[0].connection;
    REQUIRE(connection.resolution == PlanConnectionResolution::kAdapter);
    REQUIRE(connection.adapter_id == "community.pressure_grid_to_samples");
    REQUIRE(connection.adapter_version == "1.1.0");
    REQUIRE(connection.adapter_lossy);
    REQUIRE(connection.adapter_requires_confirmation);

    const auto round_trip = ExecutionPlan::from_json(result.plan->to_json());
    REQUIRE(round_trip == *result.plan);
}

TEST_CASE("GraphCompiler: rejects M13 lossy adapter without explicit confirmation",
          "[unit][compiler][m13][defensive]") {
    GraphCompiler compiler;
    const auto graph = m13_single_edge_graph("vendor.pe.pressure_grid.v1",
                                             "vendor.detector.input.v1");
    auto options = m13_options({pressure_grid_schema(), detector_payload_schema()});

    contracts::AdapterManifest adapter;
    adapter.adapter_id = "community.lossy.pressure_grid_to_samples";
    adapter.version = "1.0.0";
    adapter.input_schema_id = "vendor.pe.pressure_grid.v1";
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
    const auto graph = m13_single_edge_graph("vendor.pe.pressure_grid.v1",
                                             "vendor.detector.input.v1");
    auto options = m13_options({pressure_grid_schema(), detector_payload_schema()});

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
    const auto graph = m13_single_edge_graph("vendor.pe.pressure_grid.v1",
                                             "vendor.detector.input.v1");
    auto options = m13_options({detector_payload_schema()});

    auto result = compiler.compile(graph, options);

    REQUIRE_FALSE(result.ok());
    REQUIRE_FALSE(result.plan.has_value());
    REQUIRE(has_code(result, "OO-COMPILER-CONTRACT-003"));
}

TEST_CASE("GraphCompiler: preserves control spec in ExecutionPlan",
          "[unit][compiler][control]") {
    GraphCompiler compiler(sonar_type_registry());
    auto graph = full_sonar_graph();
    auto* control_node = graph.find_node("ray_propagation");
    REQUIRE(control_node != nullptr);
    control_node->control.kind = ControlNodeKind::kForEach;
    control_node->control.max_iterations = 8;
    control_node->control.max_elapsed_ms = 5000;
    control_node->control.parameter_pin_id = "source";
    control_node->control.attributes["scan"] = "range_m";

    auto result = compiler.compile(graph);

    REQUIRE(result.ok());
    REQUIRE(result.plan.has_value());
    const auto node_it = std::find_if(result.plan->nodes.begin(),
                                      result.plan->nodes.end(),
                                      [](const PlanNode& candidate) {
                                          return candidate.node_id == "ray_propagation";
                                      });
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
    GraphCompiler compiler(sonar_type_registry());
    auto left = BlueprintDocument::from_graph(full_sonar_graph()).value();
    auto right = BlueprintDocument::from_graph(full_sonar_graph()).value();
    left.node_payloads["manual_source"] = nlohmann::json{{"lhs", 1}, {"rhs", 1}};
    right.node_payloads["manual_source"] = nlohmann::json{{"lhs", 9}, {"rhs", 1}};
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
    const auto left_source = std::find_if(left_result.plan->nodes.begin(),
                                          left_result.plan->nodes.end(),
                                          [](const PlanNode& candidate) {
                                              return candidate.node_id == "manual_source";
                                          });
    const auto right_source = std::find_if(right_result.plan->nodes.begin(),
                                           right_result.plan->nodes.end(),
                                           [](const PlanNode& candidate) {
                                               return candidate.node_id == "manual_source";
                                           });
    REQUIRE(left_source != left_result.plan->nodes.end());
    REQUIRE(right_source != right_result.plan->nodes.end());
    REQUIRE_FALSE(left_source->configuration_digest.empty());
    REQUIRE(left_source->configuration_digest != right_source->configuration_digest);
    REQUIRE(ExecutionPlan::from_json(left_result.plan->to_json()) == *left_result.plan);

    auto layout_only = left;
    auto* layout_node = layout_only.graph.find_node("manual_source");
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
    const auto layout_source = std::find_if(layout_result.plan->nodes.begin(),
                                            layout_result.plan->nodes.end(),
                                            [](const PlanNode& candidate) {
                                                return candidate.node_id == "manual_source";
                                            });
    REQUIRE(layout_source != layout_result.plan->nodes.end());
    REQUIRE(layout_source->configuration_digest == left_source->configuration_digest);
    REQUIRE(cache::fingerprint_execution_plan(*layout_result.plan).value() ==
            cache::fingerprint_execution_plan(*left_result.plan).value());
}

TEST_CASE("GraphCompiler: BlueprintDocument payload satisfies unbound required fields",
          "[unit][compiler][blueprint_document][contracts]") {
    GraphCompiler compiler;
    auto graph = m13_single_edge_graph("vendor.pe.pressure_grid.v1",
                                       "vendor.detector.input.v1");
    contracts::FieldBinding samples;
    samples.target_field = "pressure_samples";
    samples.source = contracts::BindingSource::upstream_field("producer", "pressure_grid");
    graph.edges[0].field_bindings = {samples};

    auto document = BlueprintDocument::from_graph(std::move(graph)).value();
    document.node_payloads["consumer"] = nlohmann::json{{"sample_rate_hz", 48000.0}};
    REQUIRE(document.refresh_content_digest().ok());
    auto options = m13_options({pressure_grid_schema(), detector_payload_schema()});

    const auto result = compiler.compile(document, options);

    REQUIRE(result.ok());
    REQUIRE(result.plan.has_value());
    REQUIRE(result.plan->edges[0].connection.resolution ==
            PlanConnectionResolution::kDeclarativeMapping);
}

TEST_CASE("GraphCompiler: rejects unbounded while control node", "[unit][compiler][control][defensive]") {
    GraphCompiler compiler(sonar_type_registry());
    auto graph = full_sonar_graph();
    auto* control_node = graph.find_node("ray_propagation");
    REQUIRE(control_node != nullptr);
    control_node->control.kind = ControlNodeKind::kWhile;
    control_node->control.max_iterations = 0;
    control_node->control.max_elapsed_ms = 0;

    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    const auto* diagnostic = find_code(result, "OO-COMPILER-CONTROL-002");
    REQUIRE(diagnostic != nullptr);
    REQUIRE(diagnostic->node_id == "ray_propagation");
    REQUIRE(diagnostic->field_path.find("control") != std::string::npos);
}

TEST_CASE("GraphCompiler: rejects subworkflow control without subworkflow id",
          "[unit][compiler][control][defensive]") {
    GraphCompiler compiler(sonar_type_registry());
    auto graph = full_sonar_graph();
    auto* control_node = graph.find_node("time_domain_synthesizer");
    REQUIRE(control_node != nullptr);
    control_node->control.kind = ControlNodeKind::kSubWorkflow;
    control_node->control.subworkflow_id.clear();
    control_node->control.max_iterations = 1;

    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    const auto* diagnostic = find_code(result, "OO-COMPILER-CONTROL-003");
    REQUIRE(diagnostic != nullptr);
    REQUIRE(diagnostic->node_id == "time_domain_synthesizer");
    REQUIRE(diagnostic->field_path.find("subworkflow_id") != std::string::npos);
}

TEST_CASE("GraphCompiler: rejects pressure-field propagation for impulse synthesis", "[unit][compiler]") {
    GraphCompiler compiler(sonar_type_registry());
    auto graph = full_sonar_graph();
    auto* pin = graph.find_pin("ray_propagation", "propagation_product");
    REQUIRE(pin != nullptr);
    pin->type_id = "acoustics.PropagationProduct.pressure_field";

    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    const auto* diagnostic = find_code(result, "OO-TYPES-REL-003");
    REQUIRE(diagnostic != nullptr);
    REQUIRE(diagnostic->node_id == "time_domain_synthesizer");
    REQUIRE(diagnostic->pin_id == "propagation_product");
    REQUIRE(diagnostic->field_path == "required_capabilities");
}

TEST_CASE("GraphCompiler: rejects receiver pins mislabeled as DT detection", "[unit][compiler]") {
    GraphCompiler compiler(sonar_type_registry());
    auto graph = full_sonar_graph();
    auto* pin = graph.find_pin("towed_array_receiver", "receiver");
    REQUIRE(pin != nullptr);
    pin->type_id = "acoustics.ReceiverState.mislabeled_dt";

    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    const auto* diagnostic = find_code(result, "OO-COMPILER-DOMAIN-001");
    REQUIRE(diagnostic != nullptr);
    REQUIRE(diagnostic->node_id == "time_domain_synthesizer");
    REQUIRE(diagnostic->pin_id == "receiver");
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

    GraphCompiler compiler(sonar_type_registry());
    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    REQUIRE_FALSE(result.plan.has_value());
    REQUIRE(has_code(result, "OO-COMPILER-GRAPH-004"));
}

TEST_CASE("GraphCompiler: rejects external file inputs without adapter and mapping", "[unit][compiler]") {
    GraphCompiler compiler(sonar_type_registry());
    auto graph = full_sonar_graph();
    auto* source = graph.find_node("manual_source");
    REQUIRE(source != nullptr);
    source->adapter_id.clear();
    source->dataset_mapping_id.clear();

    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    REQUIRE(has_code(result, "OO-COMPILER-ADAPTER-001"));
    REQUIRE(has_code(result, "OO-COMPILER-ADAPTER-002"));
}

TEST_CASE("GraphCompiler: rejects TCP sources connected to non-streaming targets", "[unit][compiler]") {
    GraphCompiler compiler(sonar_type_registry());
    auto graph = full_sonar_graph();
    auto* source = graph.find_node("manual_source");
    REQUIRE(source != nullptr);
    source->input_mode = "tcp";
    source->streaming_mode = "output";

    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    const auto* diagnostic = find_code(result, "OO-COMPILER-STREAM-002");
    REQUIRE(diagnostic != nullptr);
    REQUIRE(diagnostic->node_id == "ray_propagation");
    REQUIRE(diagnostic->pin_id == "source");
}

TEST_CASE("GraphCompiler: reports unregistered graph pin type with UI context", "[unit][compiler]") {
    GraphCompiler compiler(sonar_type_registry());
    auto graph = full_sonar_graph();
    auto* pin = graph.find_pin("ambient_noise", "noise_field");
    REQUIRE(pin != nullptr);
    pin->type_id = "acoustics.NoiseField.unregistered";

    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    const auto* diagnostic = find_code(result, "OO-TYPES-REG-002");
    REQUIRE(diagnostic != nullptr);
    REQUIRE(diagnostic->node_id == "time_domain_synthesizer");
    REQUIRE(diagnostic->pin_id == "noise_field");
}

TEST_CASE("GraphCompiler: preserves blueprint validation diagnostics", "[unit][compiler]") {
    GraphCompiler compiler(sonar_type_registry());
    auto graph = full_sonar_graph();
    graph.id.clear();

    auto result = compiler.compile(graph);

    REQUIRE_FALSE(result.ok());
    REQUIRE_FALSE(result.plan.has_value());
    REQUIRE(has_code(result, "OO-BLUEPRINT-GRAPH-001"));
}

TEST_CASE("GraphCompiler: compiles the checked-in sonar workflow example", "[unit][compiler]") {
    const auto repo_root = repo_root_from_this_file();
    const auto manifest_path = repo_root / "examples" / "manifests" / "sonar_mock_manifest.json";
    const auto workflow_path = repo_root / "examples" / "workflows" / "sonar_mock_workflow.json";

    auto manifest = plugin::PluginManifest::from_json(read_text_file(manifest_path));
    plugin::PluginManifestValidator validator;
    auto manifest_result = validator.validate(manifest);
    REQUIRE(manifest_result.ok());

    auto graph = Graph::from_json(read_text_file(workflow_path));
    REQUIRE(graph.validate().ok());
    for (const auto& graph_node : graph.nodes) {
        REQUIRE(manifest.find_node(graph_node.manifest_node_id) != nullptr);
    }

    GraphCompiler compiler(sonar_type_registry());
    auto result = compiler.compile(graph);

    REQUIRE(result.ok());
    REQUIRE(result.plan.has_value());
    const auto& plan = *result.plan;
    REQUIRE(plan.nodes.size() == 9);
    REQUIRE(plan.edges.size() == 8);
    REQUIRE(plan.nodes.front().input_mode == "offline_file");
    REQUIRE(plan.nodes.front().adapter_id == "source_csv_adapter");
    REQUIRE(plan.nodes.front().dataset_mapping_id == "source_csv_mapping_v1");
    REQUIRE(plan.topological_order.front() == "manual_source");
    REQUIRE(plan.topological_order.back() == "result_writer");

    const auto round_trip = ExecutionPlan::from_json(plan.to_json());
    REQUIRE(round_trip == plan);
}
