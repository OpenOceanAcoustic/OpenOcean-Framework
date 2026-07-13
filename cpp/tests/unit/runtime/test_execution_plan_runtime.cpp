/// @file test_execution_plan_runtime.cpp
/// @brief M06 Runtime tests for executing M05 ExecutionPlan v0.

#include "openocean/compiler/execution_plan.hpp"
#include "openocean/compiler/graph_compiler.hpp"
#include "openocean/contracts/payload_schema.hpp"
#include "openocean/contracts/role_contract.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/runtime/scheduler.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

using namespace openocean;
using namespace openocean::compiler;
using namespace openocean::runtime;

namespace {

struct TempCacheRoot {
    TempCacheRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_runtime_cache_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempCacheRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

static constexpr std::string_view kArithmeticRequestSchemaId =
    "example.arithmetic.sum_request.v1";
static constexpr std::string_view kArithmeticResultSchemaId =
    "example.arithmetic.sum_result.v1";
static constexpr std::string_view kArithmeticRequestTypeId =
    "example.arithmetic.SumRequest";
static constexpr std::string_view kArithmeticResultTypeId =
    "example.arithmetic.SumResult";

cache::CacheKey cache_key_for_node(std::string node_id) {
    cache::FingerprintBuilder builder;
    builder.feed_param("node_id", node_id);
    auto fingerprint = builder.finalize();
    return cache::CacheKey{fingerprint.digest, std::move(node_id), "runtime-test@1"};
}

RunContext::DataPayload json_payload(const nlohmann::json& json) {
    const auto text = json.dump();
    return RunContext::DataPayload(text.begin(), text.end());
}

std::string payload_text(const RunContext::DataPayload& payload) {
    return std::string(payload.begin(), payload.end());
}

bool has_diagnostic_message_containing(const std::vector<diagnostics::Diagnostic>& diagnostics,
                                       std::string_view needle) {
    const std::string text(needle);
    return std::any_of(diagnostics.begin(), diagnostics.end(), [&](const auto& diagnostic) {
        return diagnostic.message.find(text) != std::string::npos;
    });
}

PlanPinContract pin(std::string id, std::string schema, std::string type) {
    PlanPinContract p;
    p.pin_id = std::move(id);
    p.schema_id = std::move(schema);
    p.type_id = std::move(type);
    return p;
}

blueprint::Pin graph_input_pin(std::string id, std::string schema_id, std::string type_id) {
    blueprint::Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = blueprint::PinDirection::kInput;
    pin.kind = blueprint::PinKind::kData;
    pin.schema_id = std::move(schema_id);
    pin.type_id = std::move(type_id);
    return pin;
}

blueprint::Pin graph_output_pin(std::string id, std::string schema_id, std::string type_id) {
    blueprint::Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = blueprint::PinDirection::kOutput;
    pin.kind = blueprint::PinKind::kData;
    pin.schema_id = std::move(schema_id);
    pin.type_id = std::move(type_id);
    return pin;
}

blueprint::Node graph_node(std::string id, std::string manifest_node_id) {
    blueprint::Node node;
    node.id = std::move(id);
    node.manifest_node_id = std::move(manifest_node_id);
    node.display_name = node.manifest_node_id;
    node.plugin_id = "openocean.mock.sonar";
    node.contract_version = 1;
    return node;
}

blueprint::Edge graph_edge(std::string id,
                           std::string from_node_id,
                           std::string from_pin_id,
                           std::string to_node_id,
                           std::string to_pin_id) {
    blueprint::Edge edge;
    edge.id = std::move(id);
    edge.from_node_id = std::move(from_node_id);
    edge.from_pin_id = std::move(from_pin_id);
    edge.to_node_id = std::move(to_node_id);
    edge.to_pin_id = std::move(to_pin_id);
    return edge;
}

types::PinType pin_type(std::string id,
                        std::string schema_id,
                        core::DomainRole role,
                        core::Capability provided = core::Capability::kNone,
                        core::Capability required = core::Capability::kNone) {
    types::PinType type;
    type.id = std::move(id);
    type.schema_id = std::move(schema_id);
    type.contract_version = 1;
    type.role = role;
    type.provided_capabilities = provided;
    type.required_capabilities = required;
    type.coordinate_frame = "ENU";
    return type;
}

types::TypeRegistry sonar_type_registry() {
    types::TypeRegistry registry;
    auto add = [&](types::PinType type) {
        auto result = registry.register_type(std::move(type));
        REQUIRE(result.ok());
    };

    add(pin_type("acoustics.SourceState", "SourceState", core::DomainRole::kSource));
    add(pin_type("acoustics.EnvironmentState", "EnvironmentState", core::DomainRole::kEnvironment));

    auto impulse = pin_type("acoustics.PropagationProduct.impulse_response",
                            "PropagationProduct",
                            core::DomainRole::kPropagation,
                            core::Capability::kArrivals | core::Capability::kImpulseResponse |
                                core::Capability::kCoherentPressure | core::Capability::kTransmissionLoss);
    impulse.propagation_product = types::PropagationProductType::kImpulseResponse;
    impulse.coherence = types::CoherenceMode::kCoherent;
    add(std::move(impulse));

    auto synth_prop = pin_type("synthesis.PropagationProduct.requires_impulse_response",
                               "PropagationProduct",
                               core::DomainRole::kSynthesis,
                               core::Capability::kNone,
                               core::Capability::kImpulseResponse);
    synth_prop.propagation_product = types::PropagationProductType::kImpulseResponse;
    synth_prop.coherence = types::CoherenceMode::kCoherent;
    add(std::move(synth_prop));

    add(pin_type("acoustics.NoiseField.ambient", "NoiseField", core::DomainRole::kNoise,
                 core::Capability::kNoiseField));
    add(pin_type("synthesis.NoiseField.required", "NoiseField", core::DomainRole::kSynthesis,
                 core::Capability::kNone, core::Capability::kNoiseField));
    add(pin_type("acoustics.ReverberationField.boundary", "ReverberationField",
                 core::DomainRole::kReverberation, core::Capability::kReverberationField));
    add(pin_type("synthesis.ReverberationField.required", "ReverberationField",
                 core::DomainRole::kSynthesis, core::Capability::kNone,
                 core::Capability::kReverberationField));
    add(pin_type("acoustics.ReceiverState", "ReceiverState", core::DomainRole::kReceiver));
    add(pin_type("synthesis.ReceiverState.required", "ReceiverState", core::DomainRole::kSynthesis));

    auto array = pin_type("signal.ArrayTimeSeries", "ArrayTimeSeries", core::DomainRole::kSynthesis,
                          core::Capability::kArrayTimeSeries);
    array.has_signal_domain = true;
    array.signal_domain = core::SignalDomain::kTimeDomain;
    array.sampling.sample_rate_hz = 48000.0;
    add(std::move(array));

    auto processing_array = pin_type("processing.ArrayTimeSeries.required", "ArrayTimeSeries",
                                     core::DomainRole::kProcessing, core::Capability::kNone,
                                     core::Capability::kArrayTimeSeries);
    processing_array.has_signal_domain = true;
    processing_array.signal_domain = core::SignalDomain::kTimeDomain;
    processing_array.sampling.sample_rate_hz = 48000.0;
    add(std::move(processing_array));

    add(pin_type("signal.ProcessingResult.doa", "ProcessingResult", core::DomainRole::kProcessing,
                 core::Capability::kDOAEstimate));
    add(pin_type("sink.ProcessingResult.required", "ProcessingResult", core::DomainRole::kDataSink,
                 core::Capability::kNone, core::Capability::kDOAEstimate));
    return registry;
}

blueprint::Graph full_sonar_graph() {
    blueprint::Graph graph;
    graph.id = "passive_sonar_minimal_chain";
    graph.metadata.name = "Passive sonar minimal chain";
    graph.metadata.version = 1;

    auto source = graph_node("manual_source", "ManualSource");
    source.adapter_id = "source_csv_adapter";
    source.dataset_mapping_id = "source_csv_mapping_v1";
    source.input_mode = "offline_file";
    source.outputs.push_back(graph_output_pin("source", "SourceState", "acoustics.SourceState"));

    auto environment = graph_node("static_environment", "StaticEnvironment");
    environment.outputs.push_back(graph_output_pin("environment", "EnvironmentState",
                                                   "acoustics.EnvironmentState"));

    auto propagation = graph_node("ray_propagation", "RayPropagationMock");
    propagation.inputs.push_back(graph_input_pin("source", "SourceState", "acoustics.SourceState"));
    propagation.inputs.push_back(graph_input_pin("environment", "EnvironmentState",
                                                 "acoustics.EnvironmentState"));
    propagation.outputs.push_back(graph_output_pin("propagation_product", "PropagationProduct",
                                                   "acoustics.PropagationProduct.impulse_response"));

    auto noise = graph_node("ambient_noise", "AmbientNoiseMock");
    noise.outputs.push_back(graph_output_pin("noise_field", "NoiseField", "acoustics.NoiseField.ambient"));

    auto reverberation = graph_node("boundary_reverberation", "BoundaryReverberationMock");
    reverberation.outputs.push_back(graph_output_pin("reverberation_field", "ReverberationField",
                                                     "acoustics.ReverberationField.boundary"));

    auto receiver = graph_node("towed_array_receiver", "TowedArrayReceiver");
    receiver.outputs.push_back(graph_output_pin("receiver", "ReceiverState", "acoustics.ReceiverState"));

    auto synthesis = graph_node("time_domain_synthesizer", "TimeDomainImpulseSynthesizer");
    synthesis.inputs.push_back(graph_input_pin("propagation_product", "PropagationProduct",
                                               "synthesis.PropagationProduct.requires_impulse_response"));
    synthesis.inputs.push_back(graph_input_pin("noise_field", "NoiseField", "synthesis.NoiseField.required"));
    synthesis.inputs.push_back(graph_input_pin("reverberation_field", "ReverberationField",
                                               "synthesis.ReverberationField.required"));
    synthesis.inputs.push_back(graph_input_pin("receiver", "ReceiverState", "synthesis.ReceiverState.required"));
    synthesis.outputs.push_back(graph_output_pin("array_timeseries", "ArrayTimeSeries", "signal.ArrayTimeSeries"));

    auto beamformer = graph_node("beamformer", "Beamformer");
    beamformer.inputs.push_back(graph_input_pin("array_timeseries", "ArrayTimeSeries",
                                                "processing.ArrayTimeSeries.required"));
    beamformer.outputs.push_back(graph_output_pin("doa_estimate", "ProcessingResult",
                                                  "signal.ProcessingResult.doa"));

    auto writer = graph_node("result_writer", "ResultWriter");
    writer.inputs.push_back(graph_input_pin("processing_result", "ProcessingResult",
                                            "sink.ProcessingResult.required"));

    REQUIRE(graph.add_node(std::move(source)));
    REQUIRE(graph.add_node(std::move(environment)));
    REQUIRE(graph.add_node(std::move(propagation)));
    REQUIRE(graph.add_node(std::move(noise)));
    REQUIRE(graph.add_node(std::move(reverberation)));
    REQUIRE(graph.add_node(std::move(receiver)));
    REQUIRE(graph.add_node(std::move(synthesis)));
    REQUIRE(graph.add_node(std::move(beamformer)));
    REQUIRE(graph.add_node(std::move(writer)));

    REQUIRE(graph.add_edge(graph_edge("e_source_to_prop", "manual_source", "source",
                                      "ray_propagation", "source")));
    REQUIRE(graph.add_edge(graph_edge("e_env_to_prop", "static_environment", "environment",
                                      "ray_propagation", "environment")));
    REQUIRE(graph.add_edge(graph_edge("e_prop_to_synth", "ray_propagation", "propagation_product",
                                      "time_domain_synthesizer", "propagation_product")));
    REQUIRE(graph.add_edge(graph_edge("e_noise_to_synth", "ambient_noise", "noise_field",
                                      "time_domain_synthesizer", "noise_field")));
    REQUIRE(graph.add_edge(graph_edge("e_reverb_to_synth", "boundary_reverberation",
                                      "reverberation_field", "time_domain_synthesizer",
                                      "reverberation_field")));
    REQUIRE(graph.add_edge(graph_edge("e_receiver_to_synth", "towed_array_receiver", "receiver",
                                      "time_domain_synthesizer", "receiver")));
    REQUIRE(graph.add_edge(graph_edge("e_synth_to_beamformer", "time_domain_synthesizer",
                                      "array_timeseries", "beamformer", "array_timeseries")));
    REQUIRE(graph.add_edge(graph_edge("e_beamformer_to_writer", "beamformer", "doa_estimate",
                                      "result_writer", "processing_result")));
    return graph;
}

PlanNode node(std::string id, std::string manifest_id) {
    PlanNode n;
    n.node_id = std::move(id);
    n.manifest_node_id = std::move(manifest_id);
    n.plugin_id = "openocean.mock.sonar";
    n.contract_version = 1;
    return n;
}

PlanEdge edge(std::string id,
              std::string from_node,
              std::string from_pin,
              std::string to_node,
              std::string to_pin) {
    PlanEdge e;
    e.edge_id = std::move(id);
    e.from_node_id = std::move(from_node);
    e.from_pin_id = std::move(from_pin);
    e.to_node_id = std::move(to_node);
    e.to_pin_id = std::move(to_pin);
    e.schema_id = "Signal";
    e.from_type_id = "signal.ArrayTimeSeries";
    e.to_type_id = "processing.ArrayTimeSeries.required";
    return e;
}

ExecutionPlan linear_plan() {
    ExecutionPlan plan;
    plan.id = "plan-passive-sonar";
    plan.graph_id = "graph-passive-sonar";

    auto source = node("manual_source", "ManualSource");
    source.adapter_id = "source_csv_adapter";
    source.dataset_mapping_id = "source_csv_mapping_v1";
    source.input_mode = "offline_file";
    source.outputs.push_back(pin("source", "SourceState", "acoustics.SourceState"));

    auto synth = node("time_domain_synthesizer", "TimeDomainImpulseSynthesizer");
    synth.inputs.push_back(pin("source", "SourceState", "acoustics.SourceState"));
    synth.outputs.push_back(pin("array_timeseries", "ArrayTimeSeries", "signal.ArrayTimeSeries"));

    auto beamformer = node("beamformer", "Beamformer");
    beamformer.inputs.push_back(pin("array_timeseries", "ArrayTimeSeries",
                                    "processing.ArrayTimeSeries.required"));
    beamformer.outputs.push_back(pin("doa_estimate", "ProcessingResult", "signal.ProcessingResult.doa"));

    plan.nodes = {source, synth, beamformer};
    plan.edges.push_back(edge("e_source_to_synth", "manual_source", "source",
                              "time_domain_synthesizer", "source"));
    plan.edges.push_back(edge("e_synth_to_beamformer", "time_domain_synthesizer",
                              "array_timeseries", "beamformer", "array_timeseries"));
    plan.topological_order = {"manual_source", "time_domain_synthesizer", "beamformer"};
    return plan;
}

ExecutionPlan independent_sources_plan() {
    ExecutionPlan plan;
    plan.id = "plan-independent-sources";
    plan.graph_id = "graph-parallel-runtime";

    auto left = node("source_left", "ManualSource");
    left.outputs.push_back(pin("source", "SourceState", "acoustics.SourceState"));

    auto right = node("source_right", "ManualSource");
    right.outputs.push_back(pin("source", "SourceState", "acoustics.SourceState"));

    plan.nodes = {left, right};
    plan.topological_order = {"source_left", "source_right"};
    return plan;
}

ExecutionPlan source_sink_plan() {
    ExecutionPlan plan;
    plan.id = "plan-source-sink";
    plan.graph_id = "graph-cache-roundtrip";

    auto source = node("manual_source", "ManualSource");
    source.adapter_id = "source_csv_adapter";
    source.dataset_mapping_id = "source_csv_mapping_v1";
    source.input_mode = "offline_file";
    source.outputs.push_back(pin("source", "SourceState", "acoustics.SourceState"));

    auto writer = node("result_writer", "ResultWriter");
    writer.inputs.push_back(pin("source", "SourceState", "acoustics.SourceState"));

    PlanEdge source_to_writer;
    source_to_writer.edge_id = "e_source_to_writer";
    source_to_writer.from_node_id = "manual_source";
    source_to_writer.from_pin_id = "source";
    source_to_writer.to_node_id = "result_writer";
    source_to_writer.to_pin_id = "source";
    source_to_writer.schema_id = "SourceState";
    source_to_writer.contract_version = 1;
    source_to_writer.from_type_id = "acoustics.SourceState";
    source_to_writer.to_type_id = "acoustics.SourceState";

    plan.nodes = {source, writer};
    plan.edges = {source_to_writer};
    plan.topological_order = {"manual_source", "result_writer"};
    return plan;
}

ExecutionPlan m13_contract_plan(PlanConnectionResolution resolution) {
    ExecutionPlan plan;
    plan.id = "plan-m13-runtime-contract";
    plan.graph_id = "graph-m13-runtime-contract";

    auto source = node("producer", "PayloadProducer");
    source.outputs.push_back(pin("out", "vendor.source.v1", "m13.source"));

    auto consumer = node("consumer", "PayloadConsumer");
    consumer.inputs.push_back(pin("in", "vendor.consumer.v1", "m13.consumer"));
    consumer.outputs.push_back(pin("out", "vendor.consumer.output.v1", "m13.consumer.output"));

    PlanEdge payload_edge;
    payload_edge.edge_id = "e_payload";
    payload_edge.from_node_id = "producer";
    payload_edge.from_pin_id = "out";
    payload_edge.to_node_id = "consumer";
    payload_edge.to_pin_id = "in";
    payload_edge.schema_id = "vendor.consumer.v1";
    payload_edge.contract_version = 1;
    payload_edge.from_type_id = "m13.source";
    payload_edge.to_type_id = "m13.consumer";
    payload_edge.connection.resolution = resolution;
    payload_edge.connection.upstream_schema_id = "vendor.source.v1";
    payload_edge.connection.downstream_schema_id = "vendor.consumer.v1";

    plan.nodes = {source, consumer};
    plan.edges = {payload_edge};
    plan.topological_order = {"producer", "consumer"};
    return plan;
}

ExecutionPlan m13_direct_contract_plan() {
    auto plan = m13_contract_plan(PlanConnectionResolution::kDirectBinding);
    plan.nodes[0].outputs[0].schema_id = "vendor.shared.v1";
    plan.nodes[1].inputs[0].schema_id = "vendor.shared.v1";
    plan.edges[0].schema_id = "vendor.shared.v1";
    plan.edges[0].connection.upstream_schema_id = "vendor.shared.v1";
    plan.edges[0].connection.downstream_schema_id = "vendor.shared.v1";
    return plan;
}

ExecutionPlan m13_adapter_contract_plan(std::string adapter_version = "1.0.0") {
    auto plan = m13_contract_plan(PlanConnectionResolution::kAdapter);
    plan.edges[0].connection.adapter_id = "community.source_to_consumer";
    plan.edges[0].connection.adapter_version = std::move(adapter_version);
    plan.edges[0].connection.adapter_lossy = true;
    plan.edges[0].connection.adapter_requires_confirmation = true;
    return plan;
}

contracts::MappingOperation mapping_op(contracts::MappingOperationKind kind, std::string argument = {}) {
    contracts::MappingOperation op;
    op.kind = kind;
    op.argument = std::move(argument);
    return op;
}

contracts::FieldBinding upstream_binding(std::string target_field,
                                         std::string source_field_path,
                                         std::vector<contracts::MappingOperation> operations = {}) {
    contracts::FieldBinding binding;
    binding.target_field = std::move(target_field);
    binding.source = contracts::BindingSource::upstream_field("producer", std::move(source_field_path));
    binding.mapping.operations = std::move(operations);
    return binding;
}

contracts::FieldBinding fixed_binding(std::string target_field,
                                      std::string value,
                                      std::vector<contracts::MappingOperation> operations = {}) {
    contracts::FieldBinding binding;
    binding.target_field = std::move(target_field);
    binding.source = contracts::BindingSource::fixed_value(std::move(value));
    binding.mapping.operations = std::move(operations);
    return binding;
}

contracts::FieldSchema payload_field(std::string id,
                                     contracts::PayloadValueType type,
                                     bool required = true) {
    contracts::FieldSchema field;
    field.id = std::move(id);
    field.type = type;
    field.required = required;
    return field;
}

contracts::PayloadSchema payload_schema(std::string schema_id,
                                        std::vector<contracts::FieldSchema> fields) {
    contracts::PayloadSchema schema;
    schema.schema_id = std::move(schema_id);
    schema.schema_version = "1.0.0";
    schema.fields = std::move(fields);
    return schema;
}

contracts::PayloadSchema m16_source_payload_schema() {
    return payload_schema("vendor.source.v1", {
        payload_field("receiver", contracts::PayloadValueType::kJson),
        payload_field("value", contracts::PayloadValueType::kFloat64, false),
    });
}

contracts::PayloadSchema m16_consumer_payload_schema() {
    return payload_schema("vendor.consumer.v1", {
        payload_field("selected_channel", contracts::PayloadValueType::kFloat64),
        payload_field("fallback_threshold", contracts::PayloadValueType::kFloat64),
        payload_field("scaled_channels", contracts::PayloadValueType::kArrayFloat64),
        payload_field("receiver_name", contracts::PayloadValueType::kString),
        payload_field("fixed_label", contracts::PayloadValueType::kString),
    });
}

ExecutionPlan m16_graph_compiled_mapping_plan(std::string selected_channel_scale = "2.0") {
    blueprint::Graph graph;
    graph.id = "graph-m16-edge-mapping";
    graph.metadata.name = "M16 edge mapping E2E";
    graph.metadata.version = 1;

    auto producer = graph_node("producer", "PayloadProducer");
    producer.outputs.push_back(graph_output_pin("out", "vendor.source.v1", "m13.source"));

    auto consumer = graph_node("consumer", "PayloadConsumer");
    consumer.inputs.push_back(graph_input_pin("in", "vendor.consumer.v1", "m13.consumer"));
    consumer.outputs.push_back(graph_output_pin("out",
                                                "vendor.consumer.output.v1",
                                                "m13.consumer.output"));

    auto edge = graph_edge("e_payload", "producer", "out", "consumer", "in");
    edge.field_bindings = {
        upstream_binding("selected_channel",
                         "receiver.channels",
                         {
                             mapping_op(contracts::MappingOperationKind::kSelect, "1"),
                             mapping_op(contracts::MappingOperationKind::kScale,
                                        std::move(selected_channel_scale)),
                             mapping_op(contracts::MappingOperationKind::kOffset, "1.0"),
                         }),
        upstream_binding("fallback_threshold",
                         "receiver.missing_threshold",
                         {
                             mapping_op(contracts::MappingOperationKind::kDefaultValue, "12.5"),
                         }),
        upstream_binding("scaled_channels",
                         "receiver.channels",
                         {
                             mapping_op(contracts::MappingOperationKind::kScale, "0.5"),
                         }),
        upstream_binding("receiver_name",
                         "receiver.metadata",
                         {
                             mapping_op(contracts::MappingOperationKind::kSelect, "name"),
                         }),
        fixed_binding("fixed_label", "\"static\""),
    };

    REQUIRE(graph.add_node(std::move(producer)));
    REQUIRE(graph.add_node(std::move(consumer)));
    REQUIRE(graph.add_edge(std::move(edge)));

    CompileOptions options;
    options.require_registered_pin_types = false;
    options.enforce_payload_contracts = true;
    options.payload_schemas = {m16_source_payload_schema(), m16_consumer_payload_schema()};

    GraphCompiler compiler;
    auto result = compiler.compile(graph, options);
    REQUIRE(result.ok());
    REQUIRE(result.plan.has_value());
    REQUIRE(result.plan->edges.size() == 1);
    REQUIRE(result.plan->edges[0].connection.resolution ==
            PlanConnectionResolution::kDeclarativeMapping);
    return std::move(*result.plan);
}

ExecutionPlan m16_declarative_mapping_plan(std::vector<contracts::FieldBinding> bindings) {
    auto plan = m13_contract_plan(PlanConnectionResolution::kDeclarativeMapping);
    plan.id = "plan-m16-runtime-mapping";
    plan.graph_id = "graph-m16-runtime-mapping";
    plan.edges[0].connection.field_bindings = std::move(bindings);
    return plan;
}

struct M16MappingRun {
    ExecutionResult result;
    std::vector<diagnostics::Diagnostic> diagnostics;
    nlohmann::json consumer_input;
    bool consumer_ran = false;
    std::string consumer_cache_key;
};

M16MappingRun run_m16_mapping_plan(ExecutionPlan plan,
                                   const nlohmann::json& source_payload,
                                   cache::FileCacheStore* cache_store = nullptr,
                                   std::filesystem::path snapshot_path = {},
                                   nlohmann::json target_payload = nullptr) {
    M16MappingRun run;
    DAGExecutor executor;
    NodeExecutorRegistry registry;

    REQUIRE(registry.register_executor("PayloadProducer", [&](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "out", "vendor.source.v1", "m13.source", json_payload(source_payload));
    }));
    REQUIRE(registry.register_executor("PayloadConsumer", [&](const PlanNode& n, RunContext& ctx) {
        if (!ctx.has_data(n.node_id, "in", "vendor.consumer.v1", "m13.consumer")) {
            throw std::runtime_error("missing M16 materialized input");
        }
        const auto input = ctx.get_data(n.node_id, "in", "vendor.consumer.v1", "m13.consumer");
        auto parsed = nlohmann::json::parse(payload_text(input), nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) {
            throw std::runtime_error("M16 materialized input is not JSON object");
        }
        run.consumer_input = std::move(parsed);
        run.consumer_ran = true;
        ctx.put_data(n.node_id, "out", "vendor.consumer.output.v1", "m13.consumer.output", {0x20});
    }));
    executor.set_node_executor_registry(&registry);

    RunContext ctx("run-" + plan.id, "m16-runtime-mapping");
    if (cache_store != nullptr) {
        ctx.set_cache_store(cache_store);
    }
    if (!snapshot_path.empty()) {
        ctx.set_run_snapshot_path(std::move(snapshot_path));
    }
    if (!target_payload.is_null()) {
        ctx.put_data("consumer",
                     "in",
                     "vendor.consumer.v1",
                     "m13.consumer",
                     json_payload(target_payload));
    }
    run.result = executor.execute(plan, ctx);
    run.diagnostics = ctx.diagnostic_sink().collect_all();
    if (auto key = ctx.cache_key_for_node("consumer")) {
        run.consumer_cache_key = key->fingerprint.to_hex();
    }
    return run;
}

contracts::PayloadSchema arithmetic_sum_request_schema() {
    contracts::PayloadSchema schema;
    schema.schema_id = std::string(kArithmeticRequestSchemaId);
    schema.schema_version = "1.0.0";
    schema.description = "Example plugin payload carrying two integer operands.";

    contracts::FieldSchema lhs;
    lhs.id = "lhs";
    lhs.type = contracts::PayloadValueType::kInt64;
    lhs.required = true;
    lhs.description = "Left operand.";
    schema.fields.push_back(std::move(lhs));

    contracts::FieldSchema rhs;
    rhs.id = "rhs";
    rhs.type = contracts::PayloadValueType::kInt64;
    rhs.required = true;
    rhs.description = "Right operand.";
    schema.fields.push_back(std::move(rhs));
    return schema;
}

contracts::PayloadSchema arithmetic_sum_result_schema() {
    contracts::PayloadSchema schema;
    schema.schema_id = std::string(kArithmeticResultSchemaId);
    schema.schema_version = "1.0.0";
    schema.description = "Example plugin payload carrying an integer sum.";

    contracts::FieldSchema sum;
    sum.id = "sum";
    sum.type = contracts::PayloadValueType::kInt64;
    sum.required = true;
    sum.description = "Sum of lhs and rhs.";
    schema.fields.push_back(std::move(sum));
    return schema;
}

ExecutionPlan arithmetic_plugin_payload_plan() {
    ExecutionPlan plan;
    plan.id = "plan-example-arithmetic";
    plan.graph_id = "graph-example-arithmetic";

    auto literal = node("literal_pair", "ExampleLiteralPair");
    literal.plugin_id = "example.arithmetic";
    literal.outputs.push_back(pin("out",
                                  std::string(kArithmeticRequestSchemaId),
                                  std::string(kArithmeticRequestTypeId)));

    auto adder = node("adder", "ExampleAdder");
    adder.plugin_id = "example.arithmetic";
    adder.inputs.push_back(pin("in",
                               std::string(kArithmeticRequestSchemaId),
                               std::string(kArithmeticRequestTypeId)));
    adder.outputs.push_back(pin("out",
                                std::string(kArithmeticResultSchemaId),
                                std::string(kArithmeticResultTypeId)));

    PlanEdge request;
    request.edge_id = "e_request";
    request.from_node_id = "literal_pair";
    request.from_pin_id = "out";
    request.to_node_id = "adder";
    request.to_pin_id = "in";
    request.schema_id = std::string(kArithmeticRequestSchemaId);
    request.contract_version = 1;
    request.from_type_id = std::string(kArithmeticRequestTypeId);
    request.to_type_id = std::string(kArithmeticRequestTypeId);
    request.connection.resolution = PlanConnectionResolution::kDirectBinding;
    request.connection.upstream_schema_id = std::string(kArithmeticRequestSchemaId);
    request.connection.downstream_schema_id = std::string(kArithmeticRequestSchemaId);

    plan.nodes = {literal, adder};
    plan.edges = {request};
    plan.topological_order = {"literal_pair", "adder"};
    return plan;
}

ExecutionPlan source_synth_writer_plan(std::string source_adapter) {
    ExecutionPlan plan;
    plan.id = "plan-source-synth-writer";
    plan.graph_id = "graph-cache-upstream";

    auto source = node("manual_source", "ManualSource");
    source.adapter_id = std::move(source_adapter);
    source.dataset_mapping_id = "source_csv_mapping_v1";
    source.input_mode = "offline_file";
    source.outputs.push_back(pin("source", "SourceState", "acoustics.SourceState"));

    auto synth = node("time_domain_synthesizer", "TimeDomainImpulseSynthesizer");
    synth.inputs.push_back(pin("source", "SourceState", "acoustics.SourceState"));
    synth.outputs.push_back(pin("array_timeseries", "ArrayTimeSeries", "signal.ArrayTimeSeries"));

    auto writer = node("result_writer", "ResultWriter");
    writer.inputs.push_back(pin("array_timeseries", "ArrayTimeSeries", "signal.ArrayTimeSeries"));

    PlanEdge source_to_synth;
    source_to_synth.edge_id = "e_source_to_synth";
    source_to_synth.from_node_id = "manual_source";
    source_to_synth.from_pin_id = "source";
    source_to_synth.to_node_id = "time_domain_synthesizer";
    source_to_synth.to_pin_id = "source";
    source_to_synth.schema_id = "SourceState";
    source_to_synth.contract_version = 1;
    source_to_synth.from_type_id = "acoustics.SourceState";
    source_to_synth.to_type_id = "acoustics.SourceState";

    PlanEdge synth_to_writer;
    synth_to_writer.edge_id = "e_synth_to_writer";
    synth_to_writer.from_node_id = "time_domain_synthesizer";
    synth_to_writer.from_pin_id = "array_timeseries";
    synth_to_writer.to_node_id = "result_writer";
    synth_to_writer.to_pin_id = "array_timeseries";
    synth_to_writer.schema_id = "ArrayTimeSeries";
    synth_to_writer.contract_version = 1;
    synth_to_writer.from_type_id = "signal.ArrayTimeSeries";
    synth_to_writer.to_type_id = "signal.ArrayTimeSeries";

    plan.nodes = {source, synth, writer};
    plan.edges = {source_to_synth, synth_to_writer};
    plan.topological_order = {"manual_source", "time_domain_synthesizer", "result_writer"};
    return plan;
}

ExecutionPlan single_control_plan(std::string node_id,
                                  std::string manifest_id,
                                  blueprint::ControlNodeKind kind) {
    ExecutionPlan plan;
    plan.id = "plan-" + node_id;
    plan.graph_id = "graph-control-runtime";
    auto control_node = node(std::move(node_id), std::move(manifest_id));
    control_node.control.kind = kind;
    control_node.control.max_iterations = 8;
    control_node.control.max_elapsed_ms = 5000;
    control_node.control.parameter_pin_id = "value";
    control_node.control.subworkflow_id = "child-plan";
    plan.nodes = {std::move(control_node)};
    plan.topological_order = {plan.nodes.front().node_id};
    return plan;
}

ExecutionPlan body_step_plan(std::string id = "body_step") {
    ExecutionPlan plan;
    plan.id = "plan-" + id;
    plan.graph_id = "graph-control-body";
    plan.nodes = {node(std::move(id), "BodyStep")};
    plan.topological_order = {plan.nodes.front().node_id};
    return plan;
}

std::filesystem::path only_runtime_cache_file(const std::filesystem::path& root) {
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (entry.is_regular_file() && entry.path().extension() == ".cache") {
            return entry.path();
        }
    }
    return {};
}

bool has_event(const std::vector<ExecutionEvent>& events,
               ExecutionEvent::Type type,
               std::string_view node_id) {
    return std::any_of(events.begin(), events.end(), [&](const auto& event) {
        return event.type == type && event.node_id == node_id;
    });
}

const ExecutionEvent* find_event(const std::vector<ExecutionEvent>& events,
                                 ExecutionEvent::Type type,
                                 std::string_view node_id) {
    const auto it = std::find_if(events.begin(), events.end(), [&](const auto& event) {
        return event.type == type && event.node_id == node_id;
    });
    return it == events.end() ? nullptr : &(*it);
}

const provenance::OutputDigest* find_output_digest(const provenance::RunSnapshot& snapshot,
                                                   std::string_view node_id,
                                                   std::string_view pin_id) {
    const auto it = std::find_if(snapshot.outputs.begin(), snapshot.outputs.end(), [&](const auto& digest) {
        return digest.node_id == node_id && digest.pin_id == pin_id;
    });
    return it == snapshot.outputs.end() ? nullptr : &(*it);
}

const provenance::InputDigest* find_input_digest(const provenance::RunSnapshot& snapshot,
                                                 std::string_view node_id,
                                                 std::string_view pin_id) {
    const auto it = std::find_if(snapshot.inputs.begin(), snapshot.inputs.end(), [&](const auto& digest) {
        return digest.node_id == node_id && digest.pin_id == pin_id;
    });
    return it == snapshot.inputs.end() ? nullptr : &(*it);
}

}  // namespace

TEST_CASE("DAGExecutor: runs GraphCompiler passive-sonar plan end to end", "[runtime][unit]") {
    GraphCompiler compiler(sonar_type_registry());
    auto compile_result = compiler.compile(full_sonar_graph());
    REQUIRE(compile_result.ok());
    REQUIRE(compile_result.plan.has_value());
    const auto& plan = *compile_result.plan;
    REQUIRE(plan.nodes.size() == 9);
    REQUIRE(plan.edges.size() == 8);

    DAGExecutor executor;
    NodeExecutorRegistry registry;
    std::atomic<bool> propagation_saw_inputs{false};
    std::atomic<bool> synthesis_saw_inputs{false};
    std::atomic<bool> beamformer_saw_signal{false};
    std::atomic<bool> writer_saw_result{false};

    REQUIRE(registry.register_executor("ManualSource", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "source", "SourceState", "acoustics.SourceState", {1});
    }));
    REQUIRE(registry.register_executor("StaticEnvironment", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "environment", "EnvironmentState", "acoustics.EnvironmentState", {2});
    }));
    REQUIRE(registry.register_executor("AmbientNoiseMock", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "noise_field", "NoiseField", "acoustics.NoiseField.ambient", {3});
    }));
    REQUIRE(registry.register_executor("BoundaryReverberationMock", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "reverberation_field", "ReverberationField",
                     "acoustics.ReverberationField.boundary", {4});
    }));
    REQUIRE(registry.register_executor("TowedArrayReceiver", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "receiver", "ReceiverState", "acoustics.ReceiverState", {5});
    }));
    REQUIRE(registry.register_executor("RayPropagationMock", [&](const PlanNode& n, RunContext& ctx) {
        const bool saw_source = ctx.has_data("manual_source", "source", "SourceState", "acoustics.SourceState");
        const bool saw_environment = ctx.has_data("static_environment", "environment", "EnvironmentState",
                                                  "acoustics.EnvironmentState");
        propagation_saw_inputs.store(saw_source && saw_environment, std::memory_order_release);
        if (!saw_source || !saw_environment) throw std::runtime_error("missing propagation inputs");
        ctx.put_data(n.node_id, "propagation_product", "PropagationProduct",
                     "acoustics.PropagationProduct.impulse_response", {6});
    }));
    REQUIRE(registry.register_executor("TimeDomainImpulseSynthesizer", [&](const PlanNode& n, RunContext& ctx) {
        const bool saw_propagation = ctx.has_data("ray_propagation", "propagation_product",
                                                  "PropagationProduct",
                                                  "acoustics.PropagationProduct.impulse_response");
        const bool saw_noise = ctx.has_data("ambient_noise", "noise_field", "NoiseField",
                                            "acoustics.NoiseField.ambient");
        const bool saw_reverb = ctx.has_data("boundary_reverberation", "reverberation_field",
                                             "ReverberationField",
                                             "acoustics.ReverberationField.boundary");
        const bool saw_receiver = ctx.has_data("towed_array_receiver", "receiver", "ReceiverState",
                                               "acoustics.ReceiverState");
        synthesis_saw_inputs.store(saw_propagation && saw_noise && saw_reverb && saw_receiver,
                                   std::memory_order_release);
        if (!saw_propagation || !saw_noise || !saw_reverb || !saw_receiver) {
            throw std::runtime_error("missing synthesis inputs");
        }
        ctx.put_data(n.node_id, "array_timeseries", "ArrayTimeSeries", "signal.ArrayTimeSeries", {7});
    }));
    REQUIRE(registry.register_executor("Beamformer", [&](const PlanNode& n, RunContext& ctx) {
        const bool saw_signal = ctx.has_data("time_domain_synthesizer", "array_timeseries",
                                             "ArrayTimeSeries", "signal.ArrayTimeSeries");
        beamformer_saw_signal.store(saw_signal, std::memory_order_release);
        if (!saw_signal) throw std::runtime_error("missing array_timeseries");
        ctx.put_data(n.node_id, "doa_estimate", "ProcessingResult", "signal.ProcessingResult.doa", {8});
    }));
    REQUIRE(registry.register_executor("ResultWriter", [&](const PlanNode&, RunContext& ctx) {
        const bool saw_result = ctx.has_data("beamformer", "doa_estimate", "ProcessingResult",
                                             "signal.ProcessingResult.doa");
        writer_saw_result.store(saw_result, std::memory_order_release);
        if (!saw_result) throw std::runtime_error("missing processing result");
    }));
    executor.set_node_executor_registry(&registry);

    std::vector<ExecutionEvent> events;
    RunContext ctx("run-compiler-runtime-e2e", "passive-sonar-e2e");
    ctx.set_event_sink([&](const ExecutionEvent& event) { events.push_back(event); });

    auto result = executor.execute(plan, ctx);

    REQUIRE(result.total_tasks == 9);
    REQUIRE(result.succeeded == 9);
    REQUIRE(result.failed == 0);
    REQUIRE(result.cancelled == 0);
    REQUIRE(result.all_succeeded);
    REQUIRE(propagation_saw_inputs.load(std::memory_order_acquire));
    REQUIRE(synthesis_saw_inputs.load(std::memory_order_acquire));
    REQUIRE(beamformer_saw_signal.load(std::memory_order_acquire));
    REQUIRE(writer_saw_result.load(std::memory_order_acquire));
    REQUIRE(has_event(events, ExecutionEvent::Type::kTaskCompleted, "result_writer"));
    const auto* source_started = find_event(events, ExecutionEvent::Type::kTaskStarted, "manual_source");
    REQUIRE(source_started != nullptr);
    REQUIRE(source_started->run_id == "run-compiler-runtime-e2e");
    REQUIRE(source_started->graph_id == "passive_sonar_minimal_chain");
    REQUIRE(source_started->plan_id == plan.id);
    REQUIRE(source_started->manifest_node_id == "ManualSource");
    REQUIRE(source_started->adapter_id == "source_csv_adapter");
    REQUIRE(source_started->dataset_mapping_id == "source_csv_mapping_v1");
    const auto* writer_completed = find_event(events, ExecutionEvent::Type::kTaskCompleted, "result_writer");
    REQUIRE(writer_completed != nullptr);
    REQUIRE(writer_completed->schema_id == "ProcessingResult");
    REQUIRE(writer_completed->type_id == "sink.ProcessingResult.required");
}

TEST_CASE("DAGExecutor: automatically writes RunSnapshot for successful ExecutionPlan",
          "[runtime][unit][provenance]") {
    TempCacheRoot temp;
    const auto snapshot_path = temp.path / "run_snapshot.json";

    DAGExecutor executor;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("ManualSource", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "source", "SourceState", "acoustics.SourceState", {1, 2, 3});
    }));
    REQUIRE(registry.register_executor("ResultWriter", [](const PlanNode&, RunContext& ctx) {
        if (!ctx.has_data("manual_source", "source", "SourceState", "acoustics.SourceState")) {
            throw std::runtime_error("missing source");
        }
    }));
    executor.set_node_executor_registry(&registry);

    std::vector<ExecutionEvent> user_events;
    RunContext ctx("run-auto-snapshot", "passive-sonar");
    ctx.set_event_sink([&](const ExecutionEvent& event) { user_events.push_back(event); });
    ctx.set_run_snapshot_path(snapshot_path);

    const auto plan = source_sink_plan();
    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(ctx.last_run_snapshot_status().ok());
    REQUIRE(std::filesystem::exists(snapshot_path));
    REQUIRE(has_event(user_events, ExecutionEvent::Type::kTaskCompleted, "result_writer"));

    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    auto snapshot = std::move(read).value();

    REQUIRE(snapshot.metadata.run_id == "run-auto-snapshot");
    REQUIRE(snapshot.metadata.graph_id == plan.graph_id);
    REQUIRE(snapshot.metadata.plan_id == plan.id);
    REQUIRE(snapshot.metadata.workflow_name == ctx.workflow_name());
    REQUIRE(snapshot.metadata.outcome == provenance::RunOutcome::kSucceeded);
    REQUIRE(snapshot.attributes.at("plan_digest").size() == 64);
    REQUIRE(snapshot.attributes.at("plan_version") == "0");

    const auto* source_output = find_output_digest(snapshot, "manual_source", "source");
    REQUIRE(source_output != nullptr);
    REQUIRE(source_output->schema_id == "SourceState");
    REQUIRE(source_output->content_type == "application/octet-stream");
    REQUIRE(source_output->size_bytes == 3);
    REQUIRE(source_output->digest.size() == 64);

    const auto* writer_input = find_input_digest(snapshot, "result_writer", "source");
    REQUIRE(writer_input != nullptr);
    REQUIRE(writer_input->schema_id == "SourceState");
    REQUIRE(writer_input->size_bytes == 3);
    REQUIRE(writer_input->digest == source_output->digest);
}

TEST_CASE("DAGExecutor: cooperative pause writes checkpoint attributes to RunSnapshot",
          "[runtime][unit][provenance][lifecycle]") {
    TempCacheRoot temp;
    const auto snapshot_path = temp.path / "paused_snapshot.json";

    DAGExecutor executor;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("ManualSource", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "source", "SourceState", "acoustics.SourceState", {1, 2, 3});
        ctx.request_pause("operator checkpoint");
    }));
    std::atomic<bool> writer_called{false};
    REQUIRE(registry.register_executor("ResultWriter", [&](const PlanNode&, RunContext&) {
        writer_called.store(true);
    }));
    executor.set_node_executor_registry(&registry);

    RunContext ctx("run-paused-snapshot", "pause-workflow");
    ctx.set_run_snapshot_path(snapshot_path);

    const auto plan = source_sink_plan();
    const auto result = executor.execute(plan, ctx);

    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(result.succeeded == 1);
    REQUIRE(result.paused == 1);
    REQUIRE_FALSE(writer_called.load());
    REQUIRE(ctx.lifecycle_state() == RunLifecycleState::kPaused);
    REQUIRE(ctx.last_run_snapshot_status().ok());

    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    const auto snapshot = std::move(read).value();

    REQUIRE(snapshot.metadata.outcome == provenance::RunOutcome::kPaused);
    REQUIRE(snapshot.attributes.at("lifecycle.state") == "paused");
    REQUIRE(snapshot.attributes.at("lifecycle.pause.reason") == "operator checkpoint");
    REQUIRE(snapshot.attributes.at("checkpoint.id") == "run-paused-snapshot.plan-source-sink.pause");
    REQUIRE(snapshot.attributes.at("checkpoint.resumable") == "true");
    REQUIRE(snapshot.attributes.at("checkpoint.completed_count") == "1");
    REQUIRE(snapshot.attributes.at("checkpoint.pending_count") == "1");
    REQUIRE(snapshot.attributes.at("checkpoint.completed_nodes") == "manual_source");
    REQUIRE(snapshot.attributes.at("checkpoint.pending_nodes") == "result_writer");
    REQUIRE(snapshot.nodes.size() == plan.nodes.size());
    const auto pending = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(), [](const auto& node) {
        return node.node_id == "result_writer";
    });
    REQUIRE(pending != snapshot.nodes.end());
    REQUIRE(pending->attributes.at("lifecycle.state") == "pending_after_pause");
}

TEST_CASE("DAGExecutor: RunSnapshot includes control attributes from ExecutionPlan",
          "[runtime][unit][provenance][control]") {
    TempCacheRoot temp;
    const auto snapshot_path = temp.path / "control_snapshot.json";
    auto plan = source_sink_plan();
    auto& source = plan.nodes.front();
    source.control.kind = blueprint::ControlNodeKind::kForEach;
    source.control.max_iterations = 4;
    source.control.max_elapsed_ms = 2000;
    source.control.parameter_pin_id = "source";
    source.control.attributes["scan"] = "range_m";

    DAGExecutor executor;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("ManualSource", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "source", "SourceState", "acoustics.SourceState", {1, 2, 3});
    }));
    REQUIRE(registry.register_executor("ResultWriter", [](const PlanNode&, RunContext& ctx) {
        if (!ctx.has_data("manual_source", "source", "SourceState", "acoustics.SourceState")) {
            throw std::runtime_error("missing source");
        }
    }));
    executor.set_node_executor_registry(&registry);

    RunContext ctx("run-control-snapshot", "control-flow");
    ctx.set_run_snapshot_path(snapshot_path);

    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(ctx.last_run_snapshot_status().ok());

    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    auto snapshot = std::move(read).value();
    const auto node_it = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(), [](const auto& record) {
        return record.node_id == "manual_source";
    });
    REQUIRE(node_it != snapshot.nodes.end());
    REQUIRE(node_it->attributes.at("control.kind") == "foreach");
    REQUIRE(node_it->attributes.at("control.max_iterations") == "4");
    REQUIRE(node_it->attributes.at("control.max_elapsed_ms") == "2000");
    REQUIRE(node_it->attributes.at("control.parameter_pin_id") == "source");
    REQUIRE(node_it->attributes.at("control.attr.scan") == "range_m");
}

TEST_CASE("DAGExecutor: plugin payload contract executes arithmetic 1 plus 1 end-to-end",
          "[runtime][unit][m13][plugin]") {
    const auto request_schema = arithmetic_sum_request_schema();
    const auto result_schema = arithmetic_sum_result_schema();
    REQUIRE(request_schema.validate().ok());
    REQUIRE(result_schema.validate().ok());
    auto parsed_request_schema = contracts::PayloadSchema::from_json(request_schema.to_json());
    auto parsed_result_schema = contracts::PayloadSchema::from_json(result_schema.to_json());
    REQUIRE(parsed_request_schema.ok());
    REQUIRE(parsed_result_schema.ok());
    REQUIRE(parsed_request_schema.value().field("lhs") != nullptr);
    REQUIRE(parsed_request_schema.value().field("rhs") != nullptr);
    REQUIRE(parsed_result_schema.value().field("sum") != nullptr);

    contracts::NodePayloadContract literal_contract;
    literal_contract.node_id = "literal_pair";
    literal_contract.role = contracts::SonarRole::kCustom;
    literal_contract.output_schema_ids = {std::string(kArithmeticRequestSchemaId)};
    REQUIRE(literal_contract.validate().ok());

    contracts::NodePayloadContract adder_contract;
    adder_contract.node_id = "adder";
    adder_contract.role = contracts::SonarRole::kProcessing;
    adder_contract.input_schema_ids = {std::string(kArithmeticRequestSchemaId)};
    adder_contract.output_schema_ids = {std::string(kArithmeticResultSchemaId)};
    REQUIRE(adder_contract.validate().ok());
    auto parsed_adder_contract = contracts::NodePayloadContract::from_json(adder_contract.to_json());
    REQUIRE(parsed_adder_contract.ok());
    REQUIRE(parsed_adder_contract.value() == adder_contract);

    TempCacheRoot temp;
    const auto snapshot_path = temp.path / "arithmetic_payload_snapshot.json";
    auto plan = arithmetic_plugin_payload_plan();
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    std::int64_t observed_sum = 0;

    REQUIRE(registry.register_executor("ExampleLiteralPair", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id,
                     "out",
                     std::string(kArithmeticRequestSchemaId),
                     std::string(kArithmeticRequestTypeId),
                     json_payload({{"lhs", 1}, {"rhs", 1}}));
    }));
    REQUIRE(registry.register_executor("ExampleAdder", [&](const PlanNode& n, RunContext& ctx) {
        if (!ctx.has_data(n.node_id,
                          "in",
                          std::string(kArithmeticRequestSchemaId),
                          std::string(kArithmeticRequestTypeId))) {
            throw std::runtime_error("missing arithmetic request payload");
        }
        const auto input_payload = ctx.get_data(n.node_id,
                                                "in",
                                                std::string(kArithmeticRequestSchemaId),
                                                std::string(kArithmeticRequestTypeId));
        const auto input = nlohmann::json::parse(payload_text(input_payload));
        observed_sum = input.at("lhs").get<std::int64_t>() + input.at("rhs").get<std::int64_t>();
        ctx.put_data(n.node_id,
                     "out",
                     std::string(kArithmeticResultSchemaId),
                     std::string(kArithmeticResultTypeId),
                     json_payload({{"sum", observed_sum}}));
    }));
    executor.set_node_executor_registry(&registry);

    RunContext ctx("run-arithmetic-payload", "m13-plugin-payload");
    ctx.set_run_snapshot_path(snapshot_path);
    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(observed_sum == 2);
    REQUIRE(ctx.has_data("adder",
                         "out",
                         std::string(kArithmeticResultSchemaId),
                         std::string(kArithmeticResultTypeId)));
    const auto output_payload = ctx.get_data("adder",
                                             "out",
                                             std::string(kArithmeticResultSchemaId),
                                             std::string(kArithmeticResultTypeId));
    const auto output = nlohmann::json::parse(payload_text(output_payload));
    REQUIRE(output.at("sum").get<std::int64_t>() == 2);

    const auto attrs = ctx.node_provenance_attributes("adder");
    REQUIRE(attrs.at("connection.e_request.resolution") == "direct_binding");
    REQUIRE(attrs.at("connection.e_request.materialized") == "true");
    REQUIRE(ctx.last_run_snapshot_status().ok());

    provenance::ProvenanceWriter writer;
    auto snapshot_read = writer.read_json(snapshot_path);
    REQUIRE(snapshot_read.ok());
    const auto snapshot = std::move(snapshot_read).value();
    REQUIRE(std::any_of(snapshot.outputs.begin(), snapshot.outputs.end(), [](const auto& output_digest) {
        return output_digest.node_id == "adder" &&
               output_digest.pin_id == "out" &&
               output_digest.schema_id == std::string(kArithmeticResultSchemaId);
    }));
}

TEST_CASE("DAGExecutor: M13 direct connection materializes downstream canonical input",
          "[runtime][unit][m13]") {
    auto plan = m13_direct_contract_plan();
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    std::vector<std::uint8_t> consumer_input;

    REQUIRE(registry.register_executor("PayloadProducer", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "out", "vendor.shared.v1", "m13.source", {0x41, 0x42});
    }));
    REQUIRE(registry.register_executor("PayloadConsumer", [&](const PlanNode& n, RunContext& ctx) {
        if (!ctx.has_data(n.node_id, "in", "vendor.shared.v1", "m13.consumer")) {
            throw std::runtime_error("missing materialized direct input");
        }
        consumer_input = ctx.get_data(n.node_id, "in", "vendor.shared.v1", "m13.consumer");
        ctx.put_data(n.node_id, "out", "vendor.consumer.output.v1", "m13.consumer.output", {0x90});
    }));
    executor.set_node_executor_registry(&registry);

    RunContext ctx("run-m13-direct", "m13-direct");
    auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(consumer_input == std::vector<std::uint8_t>{0x41, 0x42});
    const auto attrs = ctx.node_provenance_attributes("consumer");
    REQUIRE(attrs.at("connection.e_payload.resolution") == "direct_binding");
    REQUIRE(attrs.at("connection.e_payload.upstream_schema_id") == "vendor.shared.v1");
    REQUIRE(attrs.at("connection.e_payload.downstream_schema_id") == "vendor.shared.v1");
}

TEST_CASE("DAGExecutor: M13 adapter executor materializes downstream canonical input",
          "[runtime][unit][m13]") {
    auto plan = m13_adapter_contract_plan();
    DAGExecutor executor;
    NodeExecutorRegistry node_registry;
    ContractAdapterExecutorRegistry adapter_registry;
    bool adapter_called = false;
    std::vector<std::uint8_t> consumer_input;

    REQUIRE(node_registry.register_executor("PayloadProducer", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "out", "vendor.source.v1", "m13.source", {0x10});
    }));
    REQUIRE(node_registry.register_executor("PayloadConsumer", [&](const PlanNode& n, RunContext& ctx) {
        if (!ctx.has_data(n.node_id, "in", "vendor.consumer.v1", "m13.consumer")) {
            throw std::runtime_error("missing adapter output");
        }
        consumer_input = ctx.get_data(n.node_id, "in", "vendor.consumer.v1", "m13.consumer");
        ctx.put_data(n.node_id, "out", "vendor.consumer.output.v1", "m13.consumer.output", {0x20});
    }));
    REQUIRE(adapter_registry.register_executor(
        "community.source_to_consumer",
        [&](const PlanEdge& edge, RunContext& ctx) {
            adapter_called = true;
            auto input = ctx.get_data(edge.from_node_id, edge.from_pin_id,
                                      edge.connection.upstream_schema_id, edge.from_type_id);
            if (input.empty()) {
                return Status::Error(ErrorCode::kMissingDependency,
                                     "missing adapter input",
                                     "runtime",
                                     edge.to_node_id,
                                     edge.to_pin_id,
                                     "edge.input",
                                     "Execute upstream node first.");
            }
            input.push_back(0x11);
            ctx.put_data(edge.to_node_id, edge.to_pin_id,
                         edge.connection.downstream_schema_id, edge.to_type_id,
                         std::move(input));
            return Status::Ok();
        }));
    executor.set_node_executor_registry(&node_registry);
    executor.set_contract_adapter_executor_registry(&adapter_registry);

    RunContext ctx("run-m13-adapter", "m13-adapter");
    auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(adapter_called);
    REQUIRE(consumer_input == std::vector<std::uint8_t>{0x10, 0x11});
    const auto attrs = ctx.node_provenance_attributes("consumer");
    REQUIRE(attrs.at("connection.e_payload.resolution") == "adapter");
    REQUIRE(attrs.at("connection.e_payload.adapter_id") == "community.source_to_consumer");
    REQUIRE(attrs.at("connection.e_payload.adapter_version") == "1.0.0");
    REQUIRE(attrs.at("connection.e_payload.adapter_lossy") == "true");
}

TEST_CASE("DAGExecutor: M16 declarative mapping materializes select defaults and numeric transforms",
          "[runtime][unit][m16]") {
    auto plan = m16_declarative_mapping_plan({
        upstream_binding("selected_channel",
                         "receiver.channels",
                         {
                             mapping_op(contracts::MappingOperationKind::kSelect, "1"),
                             mapping_op(contracts::MappingOperationKind::kScale, "2.0"),
                             mapping_op(contracts::MappingOperationKind::kOffset, "1.0"),
                         }),
        upstream_binding("fallback_threshold",
                         "receiver.missing_threshold",
                         {
                             mapping_op(contracts::MappingOperationKind::kDefaultValue, "12.5"),
                         }),
        upstream_binding("scaled_channels",
                         "receiver.channels",
                         {
                             mapping_op(contracts::MappingOperationKind::kScale, "0.5"),
                         }),
        upstream_binding("receiver_name",
                         "receiver.metadata",
                         {
                             mapping_op(contracts::MappingOperationKind::kSelect, "name"),
                             mapping_op(contracts::MappingOperationKind::kRename),
                         }),
        fixed_binding("fixed_label", "\"static\""),
    });

    const nlohmann::json source_payload = {
        {"receiver", {
            {"channels", nlohmann::json::array({10.0, 20.0})},
            {"metadata", {{"name", "rx-a"}}},
        }},
    };
    auto run = run_m16_mapping_plan(plan, source_payload);

    REQUIRE(run.result.all_succeeded);
    REQUIRE(run.consumer_ran);
    REQUIRE(run.consumer_input.at("selected_channel").get<double>() == 41.0);
    REQUIRE(run.consumer_input.at("fallback_threshold").get<double>() == 12.5);
    REQUIRE(run.consumer_input.at("scaled_channels").at(0).get<double>() == 5.0);
    REQUIRE(run.consumer_input.at("scaled_channels").at(1).get<double>() == 10.0);
    REQUIRE(run.consumer_input.at("receiver_name").get<std::string>() == "rx-a");
    REQUIRE(run.consumer_input.at("fixed_label").get<std::string>() == "static");
    REQUIRE(run.diagnostics.empty());
}

TEST_CASE("DAGExecutor: M16 edge mapping runs from Blueprint Graph through snapshot and cache",
          "[runtime][unit][m16][compiler][snapshot][cache]") {
    TempCacheRoot temp;
    cache::FileCacheStore store(temp.path.string());
    const auto snapshot_path = temp.path / "m16_edge_mapping_snapshot.json";
    const nlohmann::json source_payload = {
        {"receiver", {
            {"channels", nlohmann::json::array({10.0, 20.0})},
            {"metadata", {{"name", "rx-a"}}},
        }},
    };

    auto run = run_m16_mapping_plan(m16_graph_compiled_mapping_plan("2.0"),
                                    source_payload,
                                    &store,
                                    snapshot_path);

    REQUIRE(run.result.all_succeeded);
    REQUIRE(run.consumer_ran);
    REQUIRE(run.consumer_input.at("selected_channel").get<double>() == 41.0);
    REQUIRE(run.consumer_input.at("fallback_threshold").get<double>() == 12.5);
    REQUIRE(run.consumer_input.at("scaled_channels").at(0).get<double>() == 5.0);
    REQUIRE(run.consumer_input.at("scaled_channels").at(1).get<double>() == 10.0);
    REQUIRE(run.consumer_input.at("receiver_name").get<std::string>() == "rx-a");
    REQUIRE(run.consumer_input.at("fixed_label").get<std::string>() == "static");
    REQUIRE_FALSE(run.consumer_cache_key.empty());

    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    const auto snapshot = std::move(read).value();
    const auto node_it = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(), [](const auto& record) {
        return record.node_id == "consumer";
    });
    REQUIRE(node_it != snapshot.nodes.end());
    REQUIRE(node_it->attributes.at("connection.e_payload.resolution") == "declarative_mapping");
    REQUIRE(node_it->attributes.at("connection.e_payload.materialized") == "true");
    REQUIRE(node_it->attributes.at("connection.e_payload.field_bindings.0.mapping.0.kind") == "select");
    REQUIRE(node_it->attributes.at("connection.e_payload.field_bindings.0.mapping.0.argument") == "1");
    REQUIRE(node_it->attributes.at("connection.e_payload.field_bindings.0.mapping.1.kind") == "scale");
    REQUIRE(node_it->attributes.at("connection.e_payload.field_bindings.0.mapping.1.argument") == "2.0");

    auto scale_1 = run_m16_mapping_plan(m16_graph_compiled_mapping_plan("1.0"),
                                        source_payload,
                                        &store);
    auto scale_3 = run_m16_mapping_plan(m16_graph_compiled_mapping_plan("3.0"),
                                        source_payload,
                                        &store);
    REQUIRE(scale_1.result.all_succeeded);
    REQUIRE(scale_3.result.all_succeeded);
    REQUIRE_FALSE(scale_1.consumer_cache_key.empty());
    REQUIRE_FALSE(scale_3.consumer_cache_key.empty());
    REQUIRE(scale_1.consumer_cache_key != scale_3.consumer_cache_key);
}

TEST_CASE("DAGExecutor: M19 version locks participate in cache and RunSnapshot report",
          "[runtime][unit][m19][cache][snapshot]") {
    TempCacheRoot temp;
    cache::FileCacheStore store(temp.path.string());
    const nlohmann::json source_payload = {
        {"receiver", {
            {"channels", nlohmann::json::array({10.0, 20.0})},
            {"metadata", {{"name", "rx-a"}}},
        }},
    };

    auto plan_v1 = m16_graph_compiled_mapping_plan("2.0");
    for (auto& node : plan_v1.nodes) {
        node.plugin_version = "1.0.0";
        node.abi_version = "m19";
        node.adapter_version = "1.0.0";
    }
    const auto snapshot_path = temp.path / "m19_version_lock_snapshot.json";
    auto run_v1 = run_m16_mapping_plan(plan_v1, source_payload, &store, snapshot_path);
    REQUIRE(run_v1.result.all_succeeded);
    REQUIRE_FALSE(run_v1.consumer_cache_key.empty());

    auto plan_v2 = plan_v1;
    auto consumer_it = std::find_if(plan_v2.nodes.begin(), plan_v2.nodes.end(), [](const auto& node) {
        return node.node_id == "consumer";
    });
    REQUIRE(consumer_it != plan_v2.nodes.end());
    consumer_it->plugin_version = "1.1.0";

    auto run_v2 = run_m16_mapping_plan(plan_v2, source_payload, &store);
    REQUIRE(run_v2.result.all_succeeded);
    REQUIRE_FALSE(run_v2.consumer_cache_key.empty());
    REQUIRE(run_v1.consumer_cache_key != run_v2.consumer_cache_key);

    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    const auto snapshot = std::move(read).value();
    REQUIRE(snapshot.attributes.at("version_lock.node.count") == "2");

    const auto node_it = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(), [](const auto& record) {
        return record.node_id == "consumer";
    });
    REQUIRE(node_it != snapshot.nodes.end());
    REQUIRE(node_it->attributes.at("version_lock.plugin_version") == "1.0.0");
    REQUIRE(node_it->attributes.at("version_lock.abi_version") == "m19");
    REQUIRE(node_it->attributes.at("connection.e_payload.upstream_schema_version") == "1.0.0");
    REQUIRE(node_it->attributes.at("connection.e_payload.downstream_schema_version") == "1.0.0");

    const auto html = report::HtmlReportBuilder{}.render(snapshot);
    REQUIRE(html.find("version_lock.plugin_version=1.0.0") != std::string::npos);
    REQUIRE(html.find("connection.e_payload.upstream_schema_version=1.0.0") != std::string::npos);
}

TEST_CASE("DAGExecutor: M16 declarative mapping records provenance for executed operations",
          "[runtime][unit][m16][provenance]") {
    auto plan = m16_declarative_mapping_plan({
        upstream_binding("selected_channel",
                         "receiver.channels",
                         {
                             mapping_op(contracts::MappingOperationKind::kSelect, "0"),
                             mapping_op(contracts::MappingOperationKind::kScale, "3.0"),
                         }),
    });
    DAGExecutor executor;
    NodeExecutorRegistry registry;

    REQUIRE(registry.register_executor("PayloadProducer", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id,
                     "out",
                     "vendor.source.v1",
                     "m13.source",
                     json_payload({{"receiver", {{"channels", nlohmann::json::array({7.0})}}}}));
    }));
    REQUIRE(registry.register_executor("PayloadConsumer", [](const PlanNode& n, RunContext& ctx) {
        if (!ctx.has_data(n.node_id, "in", "vendor.consumer.v1", "m13.consumer")) {
            throw std::runtime_error("missing M16 provenance input");
        }
        ctx.put_data(n.node_id, "out", "vendor.consumer.output.v1", "m13.consumer.output", {0x20});
    }));
    executor.set_node_executor_registry(&registry);

    RunContext ctx("run-m16-provenance", "m16-runtime-mapping");
    auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    const auto attrs = ctx.node_provenance_attributes("consumer");
    REQUIRE(attrs.at("connection.e_payload.resolution") == "declarative_mapping");
    REQUIRE(attrs.at("connection.e_payload.materialized") == "true");
    REQUIRE(attrs.at("connection.e_payload.field_bindings.0.mapping_operation_count") == "2");
    REQUIRE(attrs.at("connection.e_payload.field_bindings.0.mapping.0.kind") == "select");
    REQUIRE(attrs.at("connection.e_payload.field_bindings.0.mapping.0.argument") == "0");
    REQUIRE(attrs.at("connection.e_payload.field_bindings.0.mapping.1.kind") == "scale");
    REQUIRE(attrs.at("connection.e_payload.field_bindings.0.mapping.1.argument") == "3.0");
}

TEST_CASE("DAGExecutor: M16 declarative mapping overlays nested target paths",
          "[runtime][unit][m16][field-level]") {
    const nlohmann::json source_payload = {
        {"source", {{"freq", 75.0}, {"run_type", "Ray"}}},
    };
    const nlohmann::json default_payload = {
        {"bellhop_payload",
         {
             {"freq", 50.0},
             {"RunType", "CoherentTL"},
             {"Box_r", 1000.0},
             {"SSP", {{"interpType", "cLinear"}}},
         }},
        {"max_artifact_bytes", 1024},
    };

    auto run = run_m16_mapping_plan(
        m16_declarative_mapping_plan({
            upstream_binding("bellhop_payload.freq", "source.freq"),
            upstream_binding("bellhop_payload.RunType", "source.run_type"),
        }),
        source_payload,
        nullptr,
        {},
        default_payload);

    REQUIRE(run.result.all_succeeded);
    REQUIRE(run.consumer_ran);
    REQUIRE(run.consumer_input.at("bellhop_payload").at("freq") == 75.0);
    REQUIRE(run.consumer_input.at("bellhop_payload").at("RunType") == "Ray");
    REQUIRE(run.consumer_input.at("bellhop_payload").at("Box_r") == 1000.0);
    REQUIRE(run.consumer_input.at("bellhop_payload").at("SSP").at("interpType") == "cLinear");
    REQUIRE(run.consumer_input.at("max_artifact_bytes") == 1024);
}

TEST_CASE("DAGExecutor: M16 declarative mapping rejects unsafe runtime cases",
          "[runtime][unit][m16][defensive]") {
    const nlohmann::json source_payload = {
        {"receiver", {{"channels", nlohmann::json::array({10.0, 20.0})}}},
        {"scalar", 4.0},
        {"text", "not-a-number"},
    };

    SECTION("missing field without default fails") {
        auto run = run_m16_mapping_plan(
            m16_declarative_mapping_plan({upstream_binding("missing", "receiver.absent")}),
            source_payload);
        REQUIRE_FALSE(run.result.all_succeeded);
        REQUIRE(run.result.failed == 1);
        REQUIRE_FALSE(run.consumer_ran);
        REQUIRE(std::any_of(run.diagnostics.begin(), run.diagnostics.end(), [](const auto& diagnostic) {
            return diagnostic.code == "OO-RUNTIME-CONTRACT-003";
        }));
        REQUIRE(has_diagnostic_message_containing(run.diagnostics, "source field is missing"));
    }

    SECTION("select through scalar fails") {
        auto run = run_m16_mapping_plan(
            m16_declarative_mapping_plan({
                upstream_binding("bad_select",
                                 "scalar",
                                 {mapping_op(contracts::MappingOperationKind::kSelect, "nested")}),
            }),
            source_payload);
        REQUIRE_FALSE(run.result.all_succeeded);
        REQUIRE(run.result.failed == 1);
        REQUIRE(has_diagnostic_message_containing(run.diagnostics, "path traversed a non-container value"));
    }

    SECTION("scale rejects nonnumeric payloads") {
        auto run = run_m16_mapping_plan(
            m16_declarative_mapping_plan({
                upstream_binding("bad_scale",
                                 "text",
                                 {mapping_op(contracts::MappingOperationKind::kScale, "2.0")}),
            }),
            source_payload);
        REQUIRE_FALSE(run.result.all_succeeded);
        REQUIRE(run.result.failed == 1);
        REQUIRE(has_diagnostic_message_containing(run.diagnostics, "requires a number or numeric array"));
    }

    SECTION("scale rejects invalid numeric argument") {
        auto run = run_m16_mapping_plan(
            m16_declarative_mapping_plan({
                upstream_binding("bad_argument",
                                 "scalar",
                                 {mapping_op(contracts::MappingOperationKind::kScale, "nan")}),
            }),
            source_payload);
        REQUIRE_FALSE(run.result.all_succeeded);
        REQUIRE(run.result.failed == 1);
        REQUIRE(has_diagnostic_message_containing(run.diagnostics, "argument must be a finite number"));
    }

    SECTION("default_value still requires an argument at runtime") {
        auto run = run_m16_mapping_plan(
            m16_declarative_mapping_plan({
                upstream_binding("bad_default",
                                 "receiver.absent",
                                 {mapping_op(contracts::MappingOperationKind::kDefaultValue)}),
            }),
            source_payload);
        REQUIRE_FALSE(run.result.all_succeeded);
        REQUIRE(run.result.failed == 1);
        REQUIRE(has_diagnostic_message_containing(run.diagnostics, "requires an argument"));
    }

    SECTION("deferred unit_convert is refused") {
        auto run = run_m16_mapping_plan(
            m16_declarative_mapping_plan({
                upstream_binding("bad_unit",
                                 "scalar",
                                 {mapping_op(contracts::MappingOperationKind::kUnitConvert, "dB->Pa")}),
            }),
            source_payload);
        REQUIRE_FALSE(run.result.all_succeeded);
        REQUIRE(run.result.failed == 1);
        REQUIRE(has_diagnostic_message_containing(run.diagnostics, "operation is deferred"));
    }

    SECTION("nested target path cannot traverse an existing scalar") {
        auto run = run_m16_mapping_plan(
            m16_declarative_mapping_plan({
                upstream_binding("bellhop_payload.freq", "scalar"),
            }),
            source_payload,
            nullptr,
            {},
            nlohmann::json{{"bellhop_payload", 1}});
        REQUIRE_FALSE(run.result.all_succeeded);
        REQUIRE(run.result.failed == 1);
        REQUIRE(has_diagnostic_message_containing(run.diagnostics,
                                                  "target path traversed a non-object value"));
    }

    SECTION("invalid nested target path is rejected") {
        auto run = run_m16_mapping_plan(
            m16_declarative_mapping_plan({
                upstream_binding(".bad", "scalar"),
            }),
            source_payload,
            nullptr,
            {},
            nlohmann::json::object());
        REQUIRE_FALSE(run.result.all_succeeded);
        REQUIRE(run.result.failed == 1);
        REQUIRE(has_diagnostic_message_containing(run.diagnostics, "target path is invalid"));
    }
}

TEST_CASE("DAGExecutor: M16 mapping argument participates in runtime node cache key",
          "[runtime][unit][m16][cache]") {
    TempCacheRoot temp;
    cache::FileCacheStore store(temp.path.string());
    const nlohmann::json source_payload = {{"value", 5.0}};

    auto run_once = [&](std::string scale) {
        auto plan = m16_declarative_mapping_plan({
            upstream_binding("scaled",
                             "value",
                             {mapping_op(contracts::MappingOperationKind::kScale, std::move(scale))}),
        });
        auto run = run_m16_mapping_plan(std::move(plan), source_payload, &store);
        REQUIRE(run.result.all_succeeded);
        REQUIRE_FALSE(run.consumer_cache_key.empty());
        return run.consumer_cache_key;
    };

    const auto key_scale_1 = run_once("1.0");
    const auto key_scale_2 = run_once("2.0");

    REQUIRE(key_scale_1 != key_scale_2);
}

TEST_CASE("DAGExecutor: M13 adapter connection rejects missing adapter executor",
          "[runtime][unit][m13][defensive]") {
    auto plan = m13_adapter_contract_plan();
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("PayloadProducer", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "out", "vendor.source.v1", "m13.source", {0x10});
    }));
    REQUIRE(registry.register_executor("PayloadConsumer", [](const PlanNode&, RunContext&) {
        throw std::runtime_error("consumer must not run");
    }));
    executor.set_node_executor_registry(&registry);

    RunContext ctx("run-m13-missing-adapter", "m13-missing-adapter");
    auto result = executor.execute(plan, ctx);
    const auto diagnostics = ctx.diagnostic_sink().collect_all();

    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(result.failed == 1);
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const diagnostics::Diagnostic& diagnostic) {
        return diagnostic.code == "OO-RUNTIME-CONTRACT-004";
    }));
}

TEST_CASE("DAGExecutor: M13 adapter output schema mismatch is rejected",
          "[runtime][unit][m13][defensive]") {
    auto plan = m13_adapter_contract_plan();
    DAGExecutor executor;
    NodeExecutorRegistry node_registry;
    ContractAdapterExecutorRegistry adapter_registry;

    REQUIRE(node_registry.register_executor("PayloadProducer", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "out", "vendor.source.v1", "m13.source", {0x10});
    }));
    REQUIRE(node_registry.register_executor("PayloadConsumer", [](const PlanNode&, RunContext&) {
        throw std::runtime_error("consumer must not run after bad adapter output");
    }));
    REQUIRE(adapter_registry.register_executor(
        "community.source_to_consumer",
        [](const PlanEdge& edge, RunContext& ctx) {
            ctx.put_data(edge.to_node_id, edge.to_pin_id,
                         "vendor.wrong.v1", edge.to_type_id, {0xFF});
            return Status::Ok();
        }));
    executor.set_node_executor_registry(&node_registry);
    executor.set_contract_adapter_executor_registry(&adapter_registry);

    RunContext ctx("run-m13-schema-mismatch", "m13-schema-mismatch");
    auto result = executor.execute(plan, ctx);
    const auto diagnostics = ctx.diagnostic_sink().collect_all();

    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(result.failed == 1);
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const diagnostics::Diagnostic& diagnostic) {
        return diagnostic.code == "OO-RUNTIME-CONTRACT-006";
    }));
}

TEST_CASE("DAGExecutor: M13 adapter provenance is written to RunSnapshot",
          "[runtime][unit][m13][provenance]") {
    TempCacheRoot temp;
    const auto snapshot_path = temp.path / "m13_adapter_snapshot.json";
    auto plan = m13_adapter_contract_plan("2.0.0");
    DAGExecutor executor;
    NodeExecutorRegistry node_registry;
    ContractAdapterExecutorRegistry adapter_registry;

    REQUIRE(node_registry.register_executor("PayloadProducer", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "out", "vendor.source.v1", "m13.source", {0x10});
    }));
    REQUIRE(node_registry.register_executor("PayloadConsumer", [](const PlanNode& n, RunContext& ctx) {
        if (!ctx.has_data(n.node_id, "in", "vendor.consumer.v1", "m13.consumer")) {
            throw std::runtime_error("missing adapter input");
        }
        ctx.put_data(n.node_id, "out", "vendor.consumer.output.v1", "m13.consumer.output", {0x20});
    }));
    REQUIRE(adapter_registry.register_executor(
        "community.source_to_consumer",
        [](const PlanEdge& edge, RunContext& ctx) {
            auto input = ctx.get_data(edge.from_node_id, edge.from_pin_id,
                                      edge.connection.upstream_schema_id, edge.from_type_id);
            input.push_back(0x22);
            ctx.put_data(edge.to_node_id, edge.to_pin_id,
                         edge.connection.downstream_schema_id, edge.to_type_id,
                         std::move(input));
            return Status::Ok();
        }));
    executor.set_node_executor_registry(&node_registry);
    executor.set_contract_adapter_executor_registry(&adapter_registry);

    RunContext ctx("run-m13-snapshot", "m13-snapshot");
    ctx.set_run_snapshot_path(snapshot_path);
    auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(ctx.last_run_snapshot_status().ok());
    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    auto snapshot = std::move(read).value();
    const auto node_it = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(), [](const auto& record) {
        return record.node_id == "consumer";
    });
    REQUIRE(node_it != snapshot.nodes.end());
    REQUIRE(node_it->attributes.at("connection.e_payload.resolution") == "adapter");
    REQUIRE(node_it->attributes.at("connection.e_payload.adapter_id") == "community.source_to_consumer");
    REQUIRE(node_it->attributes.at("connection.e_payload.adapter_version") == "2.0.0");
    REQUIRE(node_it->attributes.at("connection.e_payload.adapter_executed") == "true");
}

TEST_CASE("DAGExecutor: M13 connection contract participates in runtime node cache key",
          "[runtime][unit][m13][cache]") {
    TempCacheRoot temp;
    cache::FileCacheStore store(temp.path.string());
    auto run_once = [&](std::string adapter_version) {
        auto plan = m13_adapter_contract_plan(std::move(adapter_version));
        DAGExecutor executor;
        NodeExecutorRegistry node_registry;
        ContractAdapterExecutorRegistry adapter_registry;
        REQUIRE(node_registry.register_executor("PayloadProducer", [](const PlanNode& n, RunContext& ctx) {
            ctx.put_data(n.node_id, "out", "vendor.source.v1", "m13.source", {0x10});
        }));
        REQUIRE(node_registry.register_executor("PayloadConsumer", [](const PlanNode& n, RunContext& ctx) {
            if (!ctx.has_data(n.node_id, "in", "vendor.consumer.v1", "m13.consumer")) {
                throw std::runtime_error("missing adapter input");
            }
            ctx.put_data(n.node_id, "out", "vendor.consumer.output.v1", "m13.consumer.output", {0x20});
        }));
        REQUIRE(adapter_registry.register_executor(
            "community.source_to_consumer",
            [](const PlanEdge& edge, RunContext& ctx) {
                auto input = ctx.get_data(edge.from_node_id, edge.from_pin_id,
                                          edge.connection.upstream_schema_id, edge.from_type_id);
                input.push_back(0x33);
                ctx.put_data(edge.to_node_id, edge.to_pin_id,
                             edge.connection.downstream_schema_id, edge.to_type_id,
                             std::move(input));
                return Status::Ok();
            }));
        executor.set_node_executor_registry(&node_registry);
        executor.set_contract_adapter_executor_registry(&adapter_registry);
        RunContext ctx("run-cache-" + plan.edges[0].connection.adapter_version, "m13-cache");
        ctx.set_cache_store(&store);
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.all_succeeded);
        auto key = ctx.cache_key_for_node("consumer");
        REQUIRE(key.has_value());
        return key->fingerprint.to_hex();
    };

    const auto key_v1 = run_once("1.0.0");
    const auto key_v2 = run_once("2.0.0");

    REQUIRE(key_v1 != key_v2);
}

TEST_CASE("DAGExecutor: M13 adapter is not executed when downstream cache hits",
          "[runtime][unit][m13][cache]") {
    TempCacheRoot temp;
    cache::FileCacheStore store(temp.path.string());
    int adapter_calls = 0;

    auto run_once = [&]() {
        auto plan = m13_adapter_contract_plan("1.0.0");
        DAGExecutor executor;
        NodeExecutorRegistry node_registry;
        ContractAdapterExecutorRegistry adapter_registry;
        REQUIRE(node_registry.register_executor("PayloadProducer", [](const PlanNode& n, RunContext& ctx) {
            ctx.put_data(n.node_id, "out", "vendor.source.v1", "m13.source", {0x10});
        }));
        REQUIRE(node_registry.register_executor("PayloadConsumer", [](const PlanNode& n, RunContext& ctx) {
            if (!ctx.has_data(n.node_id, "in", "vendor.consumer.v1", "m13.consumer")) {
                throw std::runtime_error("missing adapter input");
            }
            ctx.put_data(n.node_id, "out", "vendor.consumer.output.v1", "m13.consumer.output", {0x20});
        }));
        REQUIRE(adapter_registry.register_executor(
            "community.source_to_consumer",
            [&](const PlanEdge& edge, RunContext& ctx) {
                ++adapter_calls;
                auto input = ctx.get_data(edge.from_node_id, edge.from_pin_id,
                                          edge.connection.upstream_schema_id, edge.from_type_id);
                input.push_back(0x44);
                ctx.put_data(edge.to_node_id, edge.to_pin_id,
                             edge.connection.downstream_schema_id, edge.to_type_id,
                             std::move(input));
                return Status::Ok();
            }));
        executor.set_node_executor_registry(&node_registry);
        executor.set_contract_adapter_executor_registry(&adapter_registry);
        RunContext ctx("run-cache-hit-" + std::to_string(adapter_calls), "m13-cache-hit");
        ctx.set_cache_store(&store);
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.all_succeeded);
        return result;
    };

    const auto first = run_once();
    const auto second = run_once();

    REQUIRE(first.skipped_by_cache == 0);
    REQUIRE(second.skipped_by_cache >= 1);
    REQUIRE(adapter_calls == 1);
}

TEST_CASE("DAGExecutor: if control executes then branch when condition is true",
          "[runtime][unit][control]") {
    auto plan = single_control_plan("if_node", "ControlIf", blueprint::ControlNodeKind::kIf);

    ControlRuntimeOptions control_options;
    control_options.if_conditions_by_node_id["if_node"] = true;
    control_options.if_then_plans_by_node_id["if_node"] = body_step_plan("then_step");
    control_options.if_else_plans_by_node_id["if_node"] = body_step_plan("else_step");

    std::vector<std::string> executed_nodes;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("BodyStep", [&](const PlanNode& n, RunContext& child_ctx) {
        executed_nodes.push_back(n.node_id);
        const auto attrs = child_ctx.node_provenance_attributes("if_node");
        if (attrs.at("control.branch.selected") != "then") {
            throw std::runtime_error("expected then branch provenance");
        }
    }));

    std::vector<ExecutionEvent> events;
    RunContext ctx("run-if-then-control", "control-flow");
    ctx.set_event_sink([&](const ExecutionEvent& event) { events.push_back(event); });
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    executor.set_control_runtime_options(&control_options);

    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(executed_nodes == std::vector<std::string>{"then_step"});
    const auto attrs = ctx.node_provenance_attributes("if_node");
    REQUIRE(attrs.at("control.runtime.status") == "completed");
    REQUIRE(attrs.at("control.branch.selected") == "then");
    REQUIRE(attrs.at("control.branch.plan_id") == "plan-then_step");
    REQUIRE(has_event(events, ExecutionEvent::Type::kTaskCompleted, "if_node"));
    REQUIRE(has_event(events, ExecutionEvent::Type::kTaskCompleted, "then_step"));
    REQUIRE_FALSE(has_event(events, ExecutionEvent::Type::kTaskCompleted, "else_step"));
}

TEST_CASE("DAGExecutor: if control executes else branch when condition is false",
          "[runtime][unit][control]") {
    auto plan = single_control_plan("if_node", "ControlIf", blueprint::ControlNodeKind::kIf);

    ControlRuntimeOptions control_options;
    control_options.if_conditions_by_node_id["if_node"] = false;
    control_options.if_then_plans_by_node_id["if_node"] = body_step_plan("then_step");
    control_options.if_else_plans_by_node_id["if_node"] = body_step_plan("else_step");

    std::vector<std::string> executed_nodes;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("BodyStep", [&](const PlanNode& n, RunContext& child_ctx) {
        executed_nodes.push_back(n.node_id);
        const auto attrs = child_ctx.node_provenance_attributes("if_node");
        if (attrs.at("control.branch.selected") != "else") {
            throw std::runtime_error("expected else branch provenance");
        }
    }));

    RunContext ctx("run-if-else-control", "control-flow");
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    executor.set_control_runtime_options(&control_options);

    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(executed_nodes == std::vector<std::string>{"else_step"});
    const auto attrs = ctx.node_provenance_attributes("if_node");
    REQUIRE(attrs.at("control.runtime.status") == "completed");
    REQUIRE(attrs.at("control.branch.selected") == "else");
    REQUIRE(attrs.at("control.branch.plan_id") == "plan-else_step");
}

TEST_CASE("DAGExecutor: missing if condition fails defensively",
          "[runtime][unit][control][defensive]") {
    auto plan = single_control_plan("missing_if_condition", "ControlIf", blueprint::ControlNodeKind::kIf);

    ControlRuntimeOptions control_options;
    control_options.if_then_plans_by_node_id["missing_if_condition"] = body_step_plan("then_step");
    control_options.if_else_plans_by_node_id["missing_if_condition"] = body_step_plan("else_step");

    RunContext ctx("run-missing-if-condition", "control-flow");
    DAGExecutor executor;
    executor.set_control_runtime_options(&control_options);

    const auto result = executor.execute(plan, ctx);
    const auto diagnostics = ctx.diagnostic_sink().collect_all();

    REQUIRE(result.failed == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.code == "OO-RUNTIME-CONTROL-009" &&
               diagnostic.node_id == "missing_if_condition";
    }));
}

TEST_CASE("DAGExecutor: missing selected if branch plan fails defensively",
          "[runtime][unit][control][defensive]") {
    auto plan = single_control_plan("missing_if_branch", "ControlIf", blueprint::ControlNodeKind::kIf);

    ControlRuntimeOptions control_options;
    control_options.if_conditions_by_node_id["missing_if_branch"] = false;
    control_options.if_then_plans_by_node_id["missing_if_branch"] = body_step_plan("then_step");

    RunContext ctx("run-missing-if-branch", "control-flow");
    DAGExecutor executor;
    executor.set_control_runtime_options(&control_options);

    const auto result = executor.execute(plan, ctx);
    const auto diagnostics = ctx.diagnostic_sink().collect_all();

    REQUIRE(result.failed == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.code == "OO-RUNTIME-CONTROL-010" &&
               diagnostic.node_id == "missing_if_branch";
    }));
}

TEST_CASE("DAGExecutor: failing if branch propagates parent diagnostic",
          "[runtime][unit][control][defensive]") {
    auto plan = single_control_plan("bad_if", "ControlIf", blueprint::ControlNodeKind::kIf);

    ControlRuntimeOptions control_options;
    control_options.if_conditions_by_node_id["bad_if"] = true;
    control_options.if_then_plans_by_node_id["bad_if"] = body_step_plan("failing_then");
    control_options.if_else_plans_by_node_id["bad_if"] = body_step_plan("else_step");

    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("BodyStep", [](const PlanNode&, RunContext&) {
        throw std::runtime_error("then branch failed");
    }));

    RunContext ctx("run-bad-if", "control-flow");
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    executor.set_control_runtime_options(&control_options);

    const auto result = executor.execute(plan, ctx);
    const auto diagnostics = ctx.diagnostic_sink().collect_all();

    REQUIRE(result.failed == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.code == "OO-RUNTIME-CONTROL-006" &&
               diagnostic.node_id == "bad_if" &&
               diagnostic.message.find("plan-failing_then") != std::string::npos;
    }));
}

TEST_CASE("DAGExecutor: optimizer control fails with explicit unsupported diagnostic",
          "[runtime][unit][control][defensive]") {
    auto plan = single_control_plan("optimizer_node",
                                    "ControlOptimizer",
                                    blueprint::ControlNodeKind::kOptimizer);

    RunContext ctx("run-optimizer-control", "control-flow");
    DAGExecutor executor;

    const auto result = executor.execute(plan, ctx);
    const auto diagnostics = ctx.diagnostic_sink().collect_all();

    REQUIRE(result.failed == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.code == "OO-RUNTIME-CONTROL-008" &&
               diagnostic.node_id == "optimizer_node";
    }));
}

TEST_CASE("DAGExecutor: foreach control executes body plan for each value",
          "[runtime][unit][control]") {
    auto plan = single_control_plan("foreach_node", "ControlForEach", blueprint::ControlNodeKind::kForEach);
    ControlRuntimeOptions control_options;
    control_options.foreach_values_by_node_id["foreach_node"] = {
        control::ControlValue::from_string("a"),
        control::ControlValue::from_string("b"),
        control::ControlValue::from_string("c"),
    };
    control_options.body_plans_by_node_id["foreach_node"] = body_step_plan();

    std::vector<std::string> body_values;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("BodyStep", [&](const PlanNode&, RunContext& child_ctx) {
        body_values.push_back(child_ctx.node_provenance_attributes("foreach_node")
                                  .at("control.iteration.value"));
    }));

    std::vector<ExecutionEvent> events;
    RunContext ctx("run-foreach-control", "control-flow");
    ctx.set_event_sink([&](const ExecutionEvent& event) { events.push_back(event); });
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    executor.set_control_runtime_options(&control_options);

    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(body_values == std::vector<std::string>{"a", "b", "c"});
    const auto attrs = ctx.node_provenance_attributes("foreach_node");
    REQUIRE(attrs.at("control.runtime.status") == "completed");
    REQUIRE(attrs.at("control.iteration.count") == "3");
    REQUIRE(attrs.at("control.iteration.2.value") == "c");
    REQUIRE(has_event(events, ExecutionEvent::Type::kTaskCompleted, "foreach_node"));
    REQUIRE(has_event(events, ExecutionEvent::Type::kTaskCompleted, "body_step"));
}

TEST_CASE("DAGExecutor: while control stops on predicate false", "[runtime][unit][control]") {
    auto plan = single_control_plan("while_node", "ControlWhile", blueprint::ControlNodeKind::kWhile);
    plan.nodes.front().control.max_iterations = 5;

    ControlRuntimeOptions control_options;
    control_options.body_plans_by_node_id["while_node"] = body_step_plan();
    control_options.while_predicates_by_node_id["while_node"] = [](const control::IterationState& state) {
        return control::ControlResult<bool>::Ok(state.iterations() < 2);
    };

    int body_calls = 0;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("BodyStep", [&](const PlanNode&, RunContext&) {
        ++body_calls;
    }));

    RunContext ctx("run-while-control", "control-flow");
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    executor.set_control_runtime_options(&control_options);

    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(body_calls == 2);
    const auto attrs = ctx.node_provenance_attributes("while_node");
    REQUIRE(attrs.at("control.runtime.status") == "completed");
    REQUIRE(attrs.at("control.stop_reason") == std::string(control::kStopReasonPredicateFalse));
    REQUIRE(attrs.at("control.iteration.count") == "2");
}

TEST_CASE("DAGExecutor: while control obeys max iteration guard",
          "[runtime][unit][control][defensive]") {
    auto plan = single_control_plan("guarded_while", "ControlWhile", blueprint::ControlNodeKind::kWhile);
    plan.nodes.front().control.max_iterations = 2;
    plan.nodes.front().control.max_elapsed_ms = 0;

    ControlRuntimeOptions control_options;
    control_options.body_plans_by_node_id["guarded_while"] = body_step_plan();
    control_options.while_predicates_by_node_id["guarded_while"] = [](const control::IterationState&) {
        return control::ControlResult<bool>::Ok(true);
    };

    int body_calls = 0;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("BodyStep", [&](const PlanNode&, RunContext&) {
        ++body_calls;
    }));

    RunContext ctx("run-while-guard", "control-flow");
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    executor.set_control_runtime_options(&control_options);

    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(body_calls == 2);
    const auto attrs = ctx.node_provenance_attributes("guarded_while");
    REQUIRE(attrs.at("control.runtime.status") == "stopped");
    REQUIRE(attrs.at("control.stop_reason") == std::string(control::kStopReasonMaxIterations));
    REQUIRE(attrs.at("control.iteration.count") == "2");
}

TEST_CASE("DAGExecutor: foreach exact max iteration bound completes on input exhaustion",
          "[runtime][unit][control][defensive]") {
    auto plan = single_control_plan("bounded_foreach", "ControlForEach", blueprint::ControlNodeKind::kForEach);
    plan.nodes.front().control.max_iterations = 2;

    ControlRuntimeOptions control_options;
    control_options.foreach_values_by_node_id["bounded_foreach"] = {
        control::ControlValue::from_string("first"),
        control::ControlValue::from_string("second"),
    };
    control_options.body_plans_by_node_id["bounded_foreach"] = body_step_plan();

    int body_calls = 0;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("BodyStep", [&](const PlanNode&, RunContext&) {
        ++body_calls;
    }));

    RunContext ctx("run-foreach-exact-bound", "control-flow");
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    executor.set_control_runtime_options(&control_options);

    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(body_calls == 2);
    const auto attrs = ctx.node_provenance_attributes("bounded_foreach");
    REQUIRE(attrs.at("control.runtime.status") == "completed");
    REQUIRE(attrs.at("control.stop_reason") == std::string(control::kStopReasonInputExhausted));
    REQUIRE(attrs.at("control.iteration.count") == "2");
}

TEST_CASE("DAGExecutor: control flow cancellation stops before next iteration",
          "[runtime][unit][control][defensive]") {
    auto plan = single_control_plan("cancelled_foreach", "ControlForEach", blueprint::ControlNodeKind::kForEach);
    ControlRuntimeOptions control_options;
    control_options.foreach_values_by_node_id["cancelled_foreach"] = {
        control::ControlValue::from_string("a"),
        control::ControlValue::from_string("b"),
    };
    control_options.body_plans_by_node_id["cancelled_foreach"] = body_step_plan();

    int body_calls = 0;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("BodyStep", [&](const PlanNode&, RunContext& child_ctx) {
        ++body_calls;
        child_ctx.request_cancel();
    }));

    RunContext ctx("run-cancel-control", "control-flow");
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    executor.set_control_runtime_options(&control_options);

    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.cancelled == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(body_calls == 1);
    const auto attrs = ctx.node_provenance_attributes("cancelled_foreach");
    REQUIRE(attrs.at("control.runtime.status") == "cancelled");
    REQUIRE(attrs.at("control.stop_reason") == std::string(control::kStopReasonCancelled));
}

TEST_CASE("DAGExecutor: control flow pause stops before next iteration",
          "[runtime][unit][control][lifecycle]") {
    auto plan = single_control_plan("paused_foreach", "ControlForEach", blueprint::ControlNodeKind::kForEach);
    ControlRuntimeOptions control_options;
    control_options.foreach_values_by_node_id["paused_foreach"] = {
        control::ControlValue::from_string("a"),
        control::ControlValue::from_string("b"),
    };
    control_options.body_plans_by_node_id["paused_foreach"] = body_step_plan();

    int body_calls = 0;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("BodyStep", [&](const PlanNode&, RunContext& child_ctx) {
        ++body_calls;
        child_ctx.request_pause("pause after body");
    }));

    RunContext ctx("run-pause-control", "control-flow");
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    executor.set_control_runtime_options(&control_options);

    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.paused == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(body_calls == 1);
    REQUIRE(ctx.lifecycle_state() == RunLifecycleState::kPaused);
    const auto attrs = ctx.node_provenance_attributes("paused_foreach");
    REQUIRE(attrs.at("control.runtime.status") == "paused");
    REQUIRE(attrs.at("control.stop_reason") == "pause after body");
    REQUIRE(attrs.at("control.iteration.count") == "1");
}

TEST_CASE("DAGExecutor: subworkflow control executes child plan and records provenance",
          "[runtime][unit][control][provenance]") {
    TempCacheRoot temp;
    auto plan = single_control_plan("subworkflow_node",
                                    "ControlSubWorkflow",
                                    blueprint::ControlNodeKind::kSubWorkflow);
    ControlRuntimeOptions control_options;
    control_options.subworkflow_plans_by_node_id["subworkflow_node"] = body_step_plan("child_step");

    int child_calls = 0;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("BodyStep", [&](const PlanNode&, RunContext&) {
        ++child_calls;
    }));

    const auto snapshot_path = temp.path / "subworkflow_snapshot.json";
    RunContext ctx("run-subworkflow-control", "control-flow");
    ctx.set_run_snapshot_path(snapshot_path);
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    executor.set_control_runtime_options(&control_options);

    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(child_calls == 1);
    REQUIRE(ctx.last_run_snapshot_status().ok());
    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    auto snapshot = std::move(read).value();
    const auto node_it = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(), [](const auto& record) {
        return record.node_id == "subworkflow_node";
    });
    REQUIRE(node_it != snapshot.nodes.end());
    REQUIRE(node_it->attributes.at("control.runtime.status") == "completed");
    REQUIRE(node_it->attributes.at("control.subworkflow.plan_id") == "plan-child_step");
}

TEST_CASE("DAGExecutor: missing control body plan fails defensively",
          "[runtime][unit][control][defensive]") {
    auto plan = single_control_plan("missing_body", "ControlForEach", blueprint::ControlNodeKind::kForEach);
    ControlRuntimeOptions control_options;
    control_options.foreach_values_by_node_id["missing_body"] = {control::ControlValue::from_string("a")};

    RunContext ctx("run-missing-control-body", "control-flow");
    DAGExecutor executor;
    executor.set_control_runtime_options(&control_options);

    const auto result = executor.execute(plan, ctx);
    const auto diagnostics = ctx.diagnostic_sink().collect_all();

    REQUIRE(result.failed == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.code == "OO-RUNTIME-CONTROL-002" &&
               diagnostic.node_id == "missing_body";
    }));
}

TEST_CASE("DAGExecutor: failing subworkflow propagates parent diagnostic",
          "[runtime][unit][control][defensive]") {
    auto plan = single_control_plan("bad_subworkflow",
                                    "ControlSubWorkflow",
                                    blueprint::ControlNodeKind::kSubWorkflow);
    ControlRuntimeOptions control_options;
    control_options.subworkflow_plans_by_node_id["bad_subworkflow"] = body_step_plan("failing_child");

    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("BodyStep", [](const PlanNode&, RunContext&) {
        throw std::runtime_error("child failed");
    }));

    RunContext ctx("run-bad-subworkflow", "control-flow");
    DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    executor.set_control_runtime_options(&control_options);

    const auto result = executor.execute(plan, ctx);
    const auto diagnostics = ctx.diagnostic_sink().collect_all();

    REQUIRE(result.failed == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.code == "OO-RUNTIME-CONTROL-006" &&
               diagnostic.node_id == "bad_subworkflow" &&
               diagnostic.message.find("plan-failing_child") != std::string::npos;
    }));
}

TEST_CASE("DAGExecutor: automatically writes failed RunSnapshot with diagnostics",
          "[runtime][unit][provenance]") {
    TempCacheRoot temp;
    const auto snapshot_path = temp.path / "failed_snapshot.json";

    DAGExecutor executor;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("ManualSource", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "source", "SourceState", "acoustics.SourceState", {1});
    }));
    REQUIRE(registry.register_executor("TimeDomainImpulseSynthesizer", [](const PlanNode&, RunContext&) {
        throw std::runtime_error("synthesis failed for snapshot");
    }));
    executor.set_node_executor_registry(&registry);

    RunContext ctx("run-auto-snapshot-fail", "passive-sonar");
    ctx.set_run_snapshot_path(snapshot_path);
    const auto result = executor.execute(linear_plan(), ctx);

    REQUIRE(result.failed == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(ctx.last_run_snapshot_status().ok());

    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    auto snapshot = std::move(read).value();

    REQUIRE(snapshot.metadata.outcome == provenance::RunOutcome::kFailed);
    REQUIRE(std::any_of(snapshot.diagnostics.begin(), snapshot.diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.code == "OO-RUNTIME-TASK-001" &&
               diagnostic.node_id == "time_domain_synthesizer";
    }));
    const auto failed_node = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(), [](const auto& node) {
        return node.node_id == "time_domain_synthesizer";
    });
    REQUIRE(failed_node != snapshot.nodes.end());
    REQUIRE(failed_node->failed);
    REQUIRE(failed_node->message == "synthesis failed for snapshot");
}

TEST_CASE("DAGExecutor: writes RunSnapshot when ExecutionPlan is rejected before scheduling",
          "[runtime][unit][provenance]") {
    TempCacheRoot temp;
    const auto snapshot_path = temp.path / "rejected_snapshot.json";

    DAGExecutor executor;
    RunContext ctx("run-auto-snapshot-reject", "bad-plan");
    ctx.set_run_snapshot_path(snapshot_path);

    auto plan = linear_plan();
    plan.topological_order.clear();
    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.failed == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(ctx.last_run_snapshot_status().ok());

    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    auto snapshot = std::move(read).value();

    REQUIRE(snapshot.metadata.outcome == provenance::RunOutcome::kFailed);
    REQUIRE(snapshot.metadata.run_id == "run-auto-snapshot-reject");
    REQUIRE(snapshot.metadata.graph_id == plan.graph_id);
    REQUIRE(snapshot.metadata.plan_id == plan.id);
    REQUIRE(std::any_of(snapshot.diagnostics.begin(), snapshot.diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.code == "OO-RUNTIME-PLAN-002";
    }));
    REQUIRE(snapshot.attributes.find("plan_digest_error") != snapshot.attributes.end());
}

TEST_CASE("DAGExecutor: reports RunSnapshot write failure without changing ExecutionResult",
          "[runtime][unit][provenance]") {
    TempCacheRoot temp;
    const auto snapshot_path = temp.path / "missing-parent" / "run_snapshot.json";

    DAGExecutor executor;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("ManualSource", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "source", "SourceState", "acoustics.SourceState", {1, 2, 3});
    }));
    REQUIRE(registry.register_executor("ResultWriter", [](const PlanNode&, RunContext& ctx) {
        if (!ctx.has_data("manual_source", "source", "SourceState", "acoustics.SourceState")) {
            throw std::runtime_error("missing source");
        }
    }));
    executor.set_node_executor_registry(&registry);

    RunContext ctx("run-auto-snapshot-bad-path", "bad-snapshot-path");
    ctx.set_run_snapshot_path(snapshot_path);

    const auto result = executor.execute(source_sink_plan(), ctx);
    const auto diagnostics = ctx.diagnostic_sink().collect_all();

    REQUIRE(result.all_succeeded);
    REQUIRE(ctx.last_run_snapshot_status().is_error());
    REQUIRE_FALSE(std::filesystem::exists(snapshot_path));
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.code == "OO-RUNTIME-SNAPSHOT-WRITE-001";
    }));
}

TEST_CASE("DAGExecutor: executes M05 ExecutionPlan with registered executors", "[runtime][unit]") {
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    std::vector<std::string> order;
    std::atomic<bool> synth_saw_source{false};
    std::atomic<bool> beamformer_saw_signal{false};

    const bool source_registered = registry.register_executor("ManualSource", [&](const PlanNode& n, RunContext& ctx) {
        order.push_back(n.node_id);
        ctx.put_data(n.node_id, "source", "SourceState", "acoustics.SourceState", {1, 2, 3});
    });
    REQUIRE(source_registered);
    const bool synth_registered = registry.register_executor("TimeDomainImpulseSynthesizer", [&](const PlanNode& n, RunContext& ctx) {
        synth_saw_source.store(ctx.has_data("manual_source", "source", "SourceState", "acoustics.SourceState"));
        order.push_back(n.node_id);
        ctx.put_data(n.node_id, "array_timeseries", "ArrayTimeSeries", "signal.ArrayTimeSeries", {4});
    });
    REQUIRE(synth_registered);
    const bool beamformer_registered = registry.register_executor("Beamformer", [&](const PlanNode& n, RunContext& ctx) {
        beamformer_saw_signal.store(ctx.has_data("time_domain_synthesizer", "array_timeseries", "ArrayTimeSeries",
                                                 "signal.ArrayTimeSeries"));
        order.push_back(n.node_id);
    });
    REQUIRE(beamformer_registered);
    executor.set_node_executor_registry(&registry);

    std::vector<ExecutionEvent> events;
    RunContext ctx("run-m06", "passive-sonar");
    ctx.set_event_sink([&](const ExecutionEvent& event) { events.push_back(event); });

    auto result = executor.execute(linear_plan(), ctx);

    REQUIRE(result.total_tasks == 3);
    REQUIRE(result.succeeded == 3);
    REQUIRE(result.failed == 0);
    REQUIRE(result.cancelled == 0);
    REQUIRE(result.all_succeeded);
    REQUIRE(synth_saw_source.load());
    REQUIRE(beamformer_saw_signal.load());
    REQUIRE(order == std::vector<std::string>{"manual_source", "time_domain_synthesizer", "beamformer"});
    REQUIRE(has_event(events, ExecutionEvent::Type::kTaskStarted, "manual_source"));
    REQUIRE(has_event(events, ExecutionEvent::Type::kTaskCompleted, "beamformer"));
    REQUIRE(events.front().run_id == "run-m06");
    REQUIRE(events.front().graph_id == "graph-passive-sonar");
    REQUIRE(events[1].adapter_id == "source_csv_adapter");
    REQUIRE(events[1].dataset_mapping_id == "source_csv_mapping_v1");
}

TEST_CASE("DAGExecutor: rejects ExecutionPlan with missing executor", "[runtime][unit]") {
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("ManualSource", [](const PlanNode&, RunContext&) {}));
    executor.set_node_executor_registry(&registry);

    RunContext ctx("run-missing-executor", "bad");
    auto result = executor.execute(linear_plan(), ctx);

    REQUIRE(result.total_tasks == 3);
    REQUIRE(result.failed == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(ctx.diagnostic_sink().error_count() == 1);
    auto diagnostics = ctx.diagnostic_sink().collect_for_node("time_domain_synthesizer");
    REQUIRE(diagnostics.size() == 1);
    REQUIRE(diagnostics[0].code == "OO-RUNTIME-EXECUTOR-001");
}

TEST_CASE("DAGExecutor: rejects malformed ExecutionPlan before scheduling", "[runtime][unit]") {
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    executor.set_node_executor_registry(&registry);

    SECTION("empty plan") {
        RunContext ctx("run-empty-plan", "empty");
        ExecutionPlan plan;
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        REQUIRE(ctx.diagnostic_sink().error_count() == 1);
    }

    SECTION("missing topological order") {
        RunContext ctx("run-no-order", "bad");
        auto plan = linear_plan();
        plan.topological_order.clear();
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        REQUIRE(ctx.diagnostic_sink().error_count() == 1);
    }

    SECTION("edge references missing node") {
        RunContext ctx("run-bad-edge", "bad");
        auto plan = linear_plan();
        plan.edges[0].to_node_id = "missing";
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        REQUIRE(ctx.diagnostic_sink().error_count() == 1);
    }

    SECTION("edge references missing pin") {
        RunContext ctx("run-bad-pin", "bad");
        auto plan = linear_plan();
        plan.edges[0].from_pin_id = "missing_pin";
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        REQUIRE(ctx.diagnostic_sink().error_count() == 1);
        auto diagnostics = ctx.diagnostic_sink().collect_for_node("manual_source");
        REQUIRE(diagnostics.size() == 1);
        REQUIRE(diagnostics[0].code == "OO-RUNTIME-PLAN-008");
    }

    SECTION("topological order contains duplicate node") {
        RunContext ctx("run-duplicate-order", "bad");
        auto plan = linear_plan();
        plan.topological_order.push_back("beamformer");
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        auto diagnostics = ctx.diagnostic_sink().collect_for_node("beamformer");
        REQUIRE(diagnostics.size() == 1);
        REQUIRE(diagnostics[0].code == "OO-RUNTIME-PLAN-010");
    }

    SECTION("data edge source appears after target") {
        RunContext ctx("run-reversed-order", "bad");
        auto plan = linear_plan();
        plan.topological_order = {"time_domain_synthesizer", "manual_source", "beamformer"};
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        auto diagnostics = ctx.diagnostic_sink().collect_for_node("time_domain_synthesizer");
        REQUIRE(diagnostics.size() == 1);
        REQUIRE(diagnostics[0].code == "OO-RUNTIME-PLAN-011");
    }
}

TEST_CASE("DAGExecutor: propagates ExecutionPlan node failure to downstream nodes", "[runtime][unit]") {
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    std::atomic<int> executed{0};

    const bool source_registered = registry.register_executor("ManualSource", [&](const PlanNode&, RunContext&) {
        executed.fetch_add(1);
    });
    REQUIRE(source_registered);
    const bool synth_registered = registry.register_executor("TimeDomainImpulseSynthesizer", [&](const PlanNode&, RunContext&) {
        executed.fetch_add(1);
        throw std::runtime_error("synthesis failed");
    });
    REQUIRE(synth_registered);
    const bool beamformer_registered = registry.register_executor("Beamformer", [&](const PlanNode&, RunContext&) {
        executed.fetch_add(1);
    });
    REQUIRE(beamformer_registered);
    executor.set_node_executor_registry(&registry);

    std::vector<ExecutionEvent> events;
    RunContext ctx("run-fail-propagate", "passive-sonar");
    ctx.set_event_sink([&](const ExecutionEvent& event) { events.push_back(event); });

    auto result = executor.execute(linear_plan(), ctx);

    REQUIRE(result.succeeded == 1);
    REQUIRE(result.failed == 1);
    REQUIRE(result.cancelled == 1);
    REQUIRE(executed.load() == 2);
    REQUIRE(has_event(events, ExecutionEvent::Type::kTaskFailed, "time_domain_synthesizer"));
    REQUIRE(has_event(events, ExecutionEvent::Type::kTaskCancelled, "beamformer"));
}

TEST_CASE("DAGExecutor: skips cached ExecutionPlan node without executor", "[runtime][unit]") {
    DAGExecutor executor;
    RunContext ctx("run-cache", "cache");
    auto plan = linear_plan();
    plan.nodes.resize(1);
    plan.edges.clear();
    plan.topological_order = {"manual_source"};
    ctx.mark_cached_node("manual_source");

    auto result = executor.execute(plan, ctx);

    REQUIRE(result.total_tasks == 1);
    REQUIRE(result.succeeded == 0);
    REQUIRE(result.skipped_by_cache == 1);
    REQUIRE(result.all_succeeded);
}

TEST_CASE("DAGExecutor: injected CacheKey does not skip without restorable runtime artifact",
          "[runtime][unit][cache]") {
    TempCacheRoot temp;
    cache::FileCacheStore store(temp.path.string());
    const auto key = cache_key_for_node("manual_source");
    cache::CacheEntry entry;
    entry.data = {0xCA, 0xCE};
    entry.content_type = "application/vnd.openocean.runtime-cache";
    entry.producer = "test_execution_plan_runtime";
    REQUIRE(store.put(key, entry).ok());

    DAGExecutor executor;
    RunContext ctx("run-cache-store", "cache store");
    ctx.set_cache_store(&store);
    ctx.set_cache_key("manual_source", key);

    std::vector<ExecutionEvent> events;
    ctx.set_event_sink([&](const ExecutionEvent& event) { events.push_back(event); });

    auto plan = linear_plan();
    plan.nodes.resize(1);
    plan.edges.clear();
    plan.topological_order = {"manual_source"};

    auto result = executor.execute(plan, ctx);

    REQUIRE(result.total_tasks == 1);
    REQUIRE(result.succeeded == 0);
    REQUIRE(result.failed == 1);
    REQUIRE(result.skipped_by_cache == 0);
    REQUIRE_FALSE(result.all_succeeded);

    REQUIRE_FALSE(has_event(events, ExecutionEvent::Type::kTaskSkippedByCache, "manual_source"));
    const auto diagnostics = ctx.diagnostic_sink().collect_all();
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const diagnostics::Diagnostic& diagnostic) {
        return diagnostic.code == "OO-RUNTIME-CACHE-RESTORE-001";
    }));
}

TEST_CASE("DAGExecutor: cache miss still requires a runtime executor", "[runtime][unit][cache]") {
    TempCacheRoot temp;
    cache::FileCacheStore store(temp.path.string());
    const auto key = cache_key_for_node("manual_source");

    DAGExecutor executor;
    RunContext ctx("run-cache-miss", "cache miss");
    ctx.set_cache_store(&store);
    ctx.set_cache_key("manual_source", key);

    auto plan = linear_plan();
    plan.nodes.resize(1);
    plan.edges.clear();
    plan.topological_order = {"manual_source"};

    auto result = executor.execute(plan, ctx);
    const auto diagnostics = ctx.diagnostic_sink().collect_all();

    REQUIRE(result.total_tasks == 1);
    REQUIRE(result.skipped_by_cache == 0);
    REQUIRE(result.failed == 1);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const diagnostics::Diagnostic& diagnostic) {
        return diagnostic.code == "OO-RUNTIME-EXECUTOR-001";
    }));
}

TEST_CASE("DAGExecutor: second run restores cached node output for downstream nodes",
          "[runtime][unit][cache]") {
    TempCacheRoot temp;
    cache::FileCacheStore store(temp.path.string());
    const auto plan = source_sink_plan();

    DAGExecutor executor;
    NodeExecutorRegistry first_registry;
    std::atomic<int> source_runs{0};
    std::vector<std::vector<std::uint8_t>> writer_payloads;
    REQUIRE(first_registry.register_executor("ManualSource", [&](const PlanNode& n, RunContext& ctx) {
        source_runs.fetch_add(1, std::memory_order_relaxed);
        ctx.put_data(n.node_id, "source", "SourceState", "acoustics.SourceState", {0x10, 0x20});
    }));
    REQUIRE(first_registry.register_executor("ResultWriter", [&](const PlanNode&, RunContext& ctx) {
        if (!ctx.has_data("manual_source", "source", "SourceState", "acoustics.SourceState")) {
            throw std::runtime_error("missing restored source payload");
        }
        writer_payloads.push_back(ctx.get_data("manual_source", "source", "SourceState",
                                               "acoustics.SourceState"));
    }));
    executor.set_node_executor_registry(&first_registry);

    RunContext first_ctx("run-cache-fill", "cache-fill");
    first_ctx.set_cache_store(&store);
    auto first = executor.execute(plan, first_ctx);
    REQUIRE(first.all_succeeded);
    REQUIRE(first.succeeded == 2);
    REQUIRE(first.skipped_by_cache == 0);
    REQUIRE(source_runs.load(std::memory_order_relaxed) == 1);
    REQUIRE(writer_payloads.size() == 1);
    REQUIRE(writer_payloads.back() == std::vector<std::uint8_t>{0x10, 0x20});

    NodeExecutorRegistry second_registry;
    REQUIRE(second_registry.register_executor("ResultWriter", [&](const PlanNode&, RunContext& ctx) {
        if (!ctx.has_data("manual_source", "source", "SourceState", "acoustics.SourceState")) {
            throw std::runtime_error("missing restored source payload");
        }
        writer_payloads.push_back(ctx.get_data("manual_source", "source", "SourceState",
                                               "acoustics.SourceState"));
    }));
    executor.set_node_executor_registry(&second_registry);

    std::vector<ExecutionEvent> events;
    RunContext second_ctx("run-cache-hit", "cache-hit");
    second_ctx.set_cache_store(&store);
    second_ctx.set_event_sink([&](const ExecutionEvent& event) { events.push_back(event); });
    const auto snapshot_path = temp.path / "cache_hit_snapshot.json";
    second_ctx.set_run_snapshot_path(snapshot_path);

    auto second = executor.execute(plan, second_ctx);

    REQUIRE(second.total_tasks == 2);
    REQUIRE(second.succeeded == 1);
    REQUIRE(second.skipped_by_cache == 1);
    REQUIRE(second.failed == 0);
    REQUIRE(second.all_succeeded);
    REQUIRE(source_runs.load(std::memory_order_relaxed) == 1);
    REQUIRE(writer_payloads.size() == 2);
    REQUIRE(writer_payloads.back() == std::vector<std::uint8_t>{0x10, 0x20});
    REQUIRE(has_event(events, ExecutionEvent::Type::kTaskSkippedByCache, "manual_source"));
    REQUIRE(second_ctx.last_run_snapshot_status().ok());

    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    auto snapshot = std::move(read).value();
    REQUIRE(snapshot.metadata.outcome == provenance::RunOutcome::kSucceeded);
    REQUIRE(std::any_of(snapshot.cache_records.begin(), snapshot.cache_records.end(), [](const auto& record) {
        return record.node_id == "manual_source" &&
               record.outcome == "hit" &&
               !record.cache_key.empty();
    }));
}

TEST_CASE("DAGExecutor: node configuration digest invalidates runtime cache",
          "[runtime][unit][cache][blueprint_document]") {
    TempCacheRoot temp;
    cache::FileCacheStore store(temp.path.string());
    auto plan = linear_plan();
    plan.nodes.resize(1);
    plan.edges.clear();
    plan.topological_order = {"manual_source"};
    plan.blueprint_digest = "xxh256:document-v1";
    plan.nodes.front().configuration_digest = "xxh256:config-1-plus-1";

    int executions = 0;
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("ManualSource", [&](const PlanNode& node, RunContext& ctx) {
        ++executions;
        ctx.put_data(node.node_id,
                     "source",
                     "SourceState",
                     "acoustics.SourceState",
                     {static_cast<std::uint8_t>(executions)});
    }));
    executor.set_node_executor_registry(&registry);

    RunContext first_ctx("run-config-one", "configuration cache");
    first_ctx.set_cache_store(&store);
    REQUIRE(executor.execute(plan, first_ctx).all_succeeded);
    const auto first_key = first_ctx.cache_key_for_node("manual_source");
    REQUIRE(first_key.has_value());
    REQUIRE(executions == 1);

    plan.nodes.front().configuration_digest = "xxh256:config-9-plus-1";
    RunContext changed_ctx("run-config-nine", "configuration cache");
    changed_ctx.set_cache_store(&store);
    auto changed = executor.execute(plan, changed_ctx);
    const auto changed_key = changed_ctx.cache_key_for_node("manual_source");
    REQUIRE(changed.all_succeeded);
    REQUIRE(changed.skipped_by_cache == 0);
    REQUIRE(changed_key.has_value());
    REQUIRE(first_key->fingerprint != changed_key->fingerprint);
    REQUIRE(executions == 2);

    RunContext repeated_ctx("run-config-nine-repeat", "configuration cache");
    repeated_ctx.set_cache_store(&store);
    auto repeated = executor.execute(plan, repeated_ctx);
    REQUIRE(repeated.all_succeeded);
    REQUIRE(repeated.skipped_by_cache == 1);
    REQUIRE(executions == 2);
}

TEST_CASE("DAGExecutor: upstream payload changes invalidate downstream node cache",
          "[runtime][unit][cache]") {
    TempCacheRoot temp;
    cache::FileCacheStore store(temp.path.string());
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    std::atomic<int> source_runs{0};
    std::atomic<int> synth_runs{0};
    std::uint8_t source_value = 0x11;
    std::vector<std::vector<std::uint8_t>> writer_payloads;

    REQUIRE(registry.register_executor("ManualSource", [&](const PlanNode& n, RunContext& ctx) {
        source_runs.fetch_add(1, std::memory_order_relaxed);
        ctx.put_data(n.node_id, "source", "SourceState", "acoustics.SourceState", {source_value});
    }));
    REQUIRE(registry.register_executor("TimeDomainImpulseSynthesizer", [&](const PlanNode& n, RunContext& ctx) {
        synth_runs.fetch_add(1, std::memory_order_relaxed);
        auto source = ctx.get_data("manual_source", "source", "SourceState", "acoustics.SourceState");
        if (source.empty()) throw std::runtime_error("missing source");
        ctx.put_data(n.node_id, "array_timeseries", "ArrayTimeSeries", "signal.ArrayTimeSeries",
                     {static_cast<std::uint8_t>(source.front() + 1)});
    }));
    REQUIRE(registry.register_executor("ResultWriter", [&](const PlanNode&, RunContext& ctx) {
        if (!ctx.has_data("time_domain_synthesizer", "array_timeseries",
                          "ArrayTimeSeries", "signal.ArrayTimeSeries")) {
            throw std::runtime_error("missing synthesized payload");
        }
        writer_payloads.push_back(ctx.get_data("time_domain_synthesizer", "array_timeseries",
                                               "ArrayTimeSeries", "signal.ArrayTimeSeries"));
    }));
    executor.set_node_executor_registry(&registry);

    RunContext first_ctx("run-cache-upstream-a", "cache-upstream-a");
    first_ctx.set_cache_store(&store);
    auto first = executor.execute(source_synth_writer_plan("source_csv_adapter_a"), first_ctx);
    REQUIRE(first.all_succeeded);
    REQUIRE(writer_payloads.back() == std::vector<std::uint8_t>{0x12});

    source_value = 0x21;
    RunContext second_ctx("run-cache-upstream-b", "cache-upstream-b");
    second_ctx.set_cache_store(&store);
    auto second = executor.execute(source_synth_writer_plan("source_csv_adapter_b"), second_ctx);

    REQUIRE(second.all_succeeded);
    REQUIRE(source_runs.load(std::memory_order_relaxed) == 2);
    REQUIRE(synth_runs.load(std::memory_order_relaxed) == 2);
    REQUIRE(writer_payloads.size() == 2);
    REQUIRE(writer_payloads.back() == std::vector<std::uint8_t>{0x22});
}

TEST_CASE("DAGExecutor: corrupt runtime cache falls back to executor with diagnostic",
          "[runtime][unit][cache]") {
    TempCacheRoot temp;
    cache::FileCacheStore store(temp.path.string());
    const auto plan = source_sink_plan();
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    std::atomic<int> source_runs{0};
    std::vector<std::vector<std::uint8_t>> writer_payloads;

    REQUIRE(registry.register_executor("ManualSource", [&](const PlanNode& n, RunContext& ctx) {
        source_runs.fetch_add(1, std::memory_order_relaxed);
        ctx.put_data(n.node_id, "source", "SourceState", "acoustics.SourceState", {0x44});
    }));
    REQUIRE(registry.register_executor("ResultWriter", [&](const PlanNode&, RunContext& ctx) {
        if (!ctx.has_data("manual_source", "source", "SourceState", "acoustics.SourceState")) {
            throw std::runtime_error("missing source payload");
        }
        writer_payloads.push_back(ctx.get_data("manual_source", "source", "SourceState",
                                               "acoustics.SourceState"));
    }));
    executor.set_node_executor_registry(&registry);

    RunContext first_ctx("run-cache-corrupt-fill", "cache-corrupt-fill");
    first_ctx.set_cache_store(&store);
    auto first = executor.execute(plan, first_ctx);
    REQUIRE(first.all_succeeded);
    REQUIRE(source_runs.load(std::memory_order_relaxed) == 1);

    const auto cache_file = only_runtime_cache_file(temp.path);
    REQUIRE_FALSE(cache_file.empty());
    {
        std::fstream file(cache_file, std::ios::binary | std::ios::in | std::ios::out);
        REQUIRE(file.good());
        file.seekp(-1, std::ios::end);
        const char corrupt = static_cast<char>(0x7F);
        file.write(&corrupt, 1);
    }

    RunContext second_ctx("run-cache-corrupt-recompute", "cache-corrupt-recompute");
    second_ctx.set_cache_store(&store);
    auto second = executor.execute(plan, second_ctx);
    const auto diagnostics = second_ctx.diagnostic_sink().collect_all();

    REQUIRE(second.all_succeeded);
    REQUIRE(second.succeeded == 2);
    REQUIRE(second.skipped_by_cache == 0);
    REQUIRE(source_runs.load(std::memory_order_relaxed) == 2);
    REQUIRE(writer_payloads.back() == std::vector<std::uint8_t>{0x44});
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const diagnostics::Diagnostic& diagnostic) {
        return diagnostic.code == "OO-RUNTIME-CACHE-READ-001";
    }));
}

TEST_CASE("DAGExecutor: cancels ExecutionPlan before scheduling executors", "[runtime][unit]") {
    TempCacheRoot temp;
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    std::atomic<int> executed{0};
    const bool registered = registry.register_executor("ManualSource", [&](const PlanNode&, RunContext&) {
        executed.fetch_add(1);
    });
    REQUIRE(registered);
    executor.set_node_executor_registry(&registry);

    RunContext ctx("run-pre-cancel", "cancel");
    const auto snapshot_path = temp.path / "cancelled_snapshot.json";
    ctx.set_run_snapshot_path(snapshot_path);
    ctx.request_cancel();
    auto plan = linear_plan();

    auto result = executor.execute(plan, ctx);

    REQUIRE(result.total_tasks == 3);
    REQUIRE(result.succeeded == 0);
    REQUIRE(result.failed == 0);
    REQUIRE(result.cancelled == 3);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(executed.load() == 0);
    REQUIRE(ctx.last_run_snapshot_status().ok());

    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    auto snapshot = std::move(read).value();
    REQUIRE(snapshot.metadata.outcome == provenance::RunOutcome::kCancelled);
    REQUIRE(std::any_of(snapshot.nodes.begin(), snapshot.nodes.end(), [](const auto& node) {
        return node.node_id == "manual_source" && node.cancelled;
    }));
}

TEST_CASE("DAGExecutor: serializes EventSink callbacks from parallel ExecutionPlan nodes", "[runtime][unit]") {
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    const bool registered = registry.register_executor("ManualSource", [](const PlanNode&, RunContext&) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    });
    REQUIRE(registered);
    executor.set_node_executor_registry(&registry);

    std::atomic<int> active_callbacks{0};
    std::atomic<int> max_active_callbacks{0};
    std::atomic<int> event_count{0};
    RunContext ctx("run-event-serialization", "parallel-events");
    ctx.set_event_sink([&](const ExecutionEvent&) {
        const int current = active_callbacks.fetch_add(1, std::memory_order_acq_rel) + 1;
        int previous = max_active_callbacks.load(std::memory_order_acquire);
        while (current > previous
               && !max_active_callbacks.compare_exchange_weak(previous, current,
                                                              std::memory_order_acq_rel)) {
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        event_count.fetch_add(1, std::memory_order_relaxed);
        active_callbacks.fetch_sub(1, std::memory_order_acq_rel);
    });

    auto result = executor.execute(independent_sources_plan(), ctx);

    REQUIRE(result.total_tasks == 2);
    REQUIRE(result.succeeded == 2);
    REQUIRE(result.failed == 0);
    REQUIRE(result.all_succeeded);
    REQUIRE(event_count.load(std::memory_order_acquire) >= 6);
    REQUIRE(max_active_callbacks.load(std::memory_order_acquire) == 1);
}

TEST_CASE("DAGExecutor: does not strand a ready dependent at worker completion",
          "[runtime][unit][scheduler]") {
    DAGExecutor executor;
    NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("ManualSource", [](const PlanNode& n, RunContext& ctx) {
        ctx.put_data(n.node_id, "source", "SourceState", "acoustics.SourceState", {1});
    }));
    REQUIRE(registry.register_executor("ResultWriter", [](const PlanNode&, RunContext&) {}));
    executor.set_node_executor_registry(&registry);

    const auto plan = source_sink_plan();
    for (int iteration = 0; iteration < 100; ++iteration) {
        RunContext ctx("run-scheduler-boundary-" + std::to_string(iteration), "scheduler-boundary");
        const auto result = executor.execute(plan, ctx);
        INFO("iteration=" << iteration);
        REQUIRE(result.all_succeeded);
        const auto diagnostics = ctx.diagnostic_sink().collect_all();
        REQUIRE(std::none_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
            return diagnostic.code == "OO-RUNTIME-SCHEDULER-001";
        }));
    }
}

TEST_CASE("Scheduler: ready work is not reported as stranded", "[runtime][unit][scheduler]") {
    Scheduler scheduler;
    scheduler.register_task(1, {});
    scheduler.register_task(2, {1});
    REQUIRE(scheduler.take_ready_tasks() == std::vector<TaskId>{1});

    scheduler.mark_completed(1, true);

    REQUIRE_FALSE(scheduler.is_stranded(0));
    REQUIRE(scheduler.take_ready_tasks() == std::vector<TaskId>{2});
}

TEST_CASE("NodeExecutorRegistry: rejects duplicate executors and can clear", "[runtime][unit]") {
    NodeExecutorRegistry registry;
    REQUIRE(registry.size() == 0);
    REQUIRE(registry.find_executor("ManualSource") == nullptr);
    REQUIRE_FALSE(registry.register_executor("", [](const PlanNode&, RunContext&) {}));
    REQUIRE_FALSE(registry.register_executor("ManualSource", {}));
    REQUIRE(registry.register_executor("ManualSource", [](const PlanNode&, RunContext&) {}));
    REQUIRE_FALSE(registry.register_executor("ManualSource", [](const PlanNode&, RunContext&) {}));
    REQUIRE(registry.size() == 1);
    REQUIRE(registry.find_executor("ManualSource") != nullptr);
    registry.clear();
    REQUIRE(registry.size() == 0);
    REQUIRE(registry.find_executor("ManualSource") == nullptr);
}

TEST_CASE("RunContext: data store isolates canonical node pin contracts", "[runtime][unit]") {
    RunContext ctx("run-data", "data");
    ctx.put_data("node-a", "out", "SchemaA", "type.A", {1, 2});
    ctx.put_data("node-a", "out", "SchemaA", "type.B", {3});

    REQUIRE(ctx.has_data("node-a", "out", "SchemaA", "type.A"));
    REQUIRE(ctx.has_data("node-a", "out", "SchemaA", "type.B"));
    REQUIRE(ctx.get_data("node-a", "out", "SchemaA", "type.A").size() == 2);
    REQUIRE(ctx.get_data("node-a", "out", "SchemaA", "type.B").size() == 1);
    REQUIRE_FALSE(ctx.has_data("node-a", "out", "SchemaB", "type.A"));
}
