#include "openocean/process/protocol_worker_runtime.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/wire/stable_abi.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <string>
#include <system_error>
#include <thread>
#include <future>

using namespace openocean;
using namespace openocean::process;
using namespace std::chrono_literals;

#ifndef OO_PROCESS_POOL_MOCK_WORKER_PATH
#define OO_PROCESS_POOL_MOCK_WORKER_PATH ""
#endif

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_protocol_worker_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

void require_worker_available() {
    REQUIRE(std::string(OO_PROCESS_POOL_MOCK_WORKER_PATH).empty() == false);
    REQUIRE(std::filesystem::exists(OO_PROCESS_POOL_MOCK_WORKER_PATH));
}

ProcessPoolKey make_key(std::uint64_t generation = 7) {
    ProcessPoolKey key;
    key.plugin_id = "example.protocol.sum";
    key.plugin_version = "1.0.0";
    key.abi_version = "openocean.process.abi.v1";
    key.manifest_node_id = std::string(kProtocolWorkerManifestNodeId);
    key.cache_identity = "sum.contract.v1";
    key.executable_digest = "sha256:test-worker";
    key.protocol_version = kProcessWorkerProtocol;
    key.environment_fingerprint = "env:empty";
    key.generation = generation;
    return key;
}

ProcessWorkerSpec make_worker_spec(const std::filesystem::path& root) {
    ProcessWorkerSpec spec;
    spec.executable = std::filesystem::path(OO_PROCESS_POOL_MOCK_WORKER_PATH);
    spec.pool_root = root;
    spec.protocol_version = kProcessWorkerProtocol;
    spec.cache_identity = "sum.contract.v1";
    spec.executable_digest = "sha256:test-worker";
    spec.environment_fingerprint = "env:empty";
    spec.init_timeout = 1000ms;
    spec.run_timeout = 1000ms;
    spec.control_timeout = 1000ms;
    spec.max_stdout_bytes = 32U * 1024U;
    spec.max_stderr_bytes = 8U * 1024U;
    spec.max_message_bytes = 32U * 1024U;
    return spec;
}

contracts::PayloadSchema stable_sum_schema() {
    contracts::PayloadSchema schema;
    schema.schema_id = "example.protocol.sum_request.v1";
    schema.schema_version = "1";
    contracts::FieldSchema lhs;
    lhs.id = "lhs";
    lhs.type = contracts::PayloadValueType::kFloat64;
    lhs.required = true;
    contracts::FieldSchema rhs;
    rhs.id = "rhs";
    rhs.type = contracts::PayloadValueType::kFloat64;
    rhs.required = true;
    schema.fields = {lhs, rhs};
    return schema;
}

ProtocolWorkerRuntimeSpec make_runtime_spec(const std::filesystem::path& root,
                                            std::uint64_t generation = 7) {
    ProtocolWorkerRuntimeSpec spec;
    spec.pool_key = make_key(generation);
    spec.worker = make_worker_spec(root);
    spec.input_pin_id = "input";
    spec.output_pin_id = "output";
    spec.use_pool = true;
    return spec;
}

ProtocolWorkerRuntimeSpec make_v3_runtime_spec(const std::filesystem::path& root,
                                               std::uint64_t generation = 7) {
    auto spec = make_runtime_spec(root, generation);
    spec.pool_key.protocol_version = kProcessWorkerProtocolV3;
    spec.pool_key.cache_identity = "sum.stable.contract.v1";
    spec.worker.protocol_version = kProcessWorkerProtocolV3;
    spec.worker.cache_identity = "sum.stable.contract.v1";
    return spec;
}

ProtocolWorkerRuntimeSpec make_v4_runtime_spec(const std::filesystem::path& root) {
    auto spec = make_runtime_spec(root);
    spec.pool_key.protocol_version = kProcessWorkerProtocolV4;
    spec.worker.protocol_version = kProcessWorkerProtocolV4;
    return spec;
}

ProtocolWorkerPayload payload(nlohmann::json json) {
    const auto text = json.dump();
    return ProtocolWorkerPayload(text.begin(), text.end());
}

ProcessPoolPolicy test_policy() {
    ProcessPoolPolicy policy;
    policy.max_workers = 1;
    policy.lease_timeout = 250ms;
    policy.idle_ttl = 5s;
    policy.max_requests_per_worker = 8;
    policy.reset_after_run = true;
    return policy;
}

compiler::ExecutionPlan protocol_plan(const ProtocolWorkerRuntimeSpec& spec,
                                      std::string adapter_id = {}) {
    compiler::PlanPinContract output;
    output.pin_id = spec.output_pin_id;
    output.schema_id = "ProtocolJson";
    output.contract_version = 1;
    output.type_id = "protocol.json";

    compiler::PlanNode node;
    node.node_id = "worker";
    node.manifest_node_id = std::string(kProtocolWorkerManifestNodeId);
    node.plugin_id = spec.pool_key.plugin_id;
    node.plugin_version = spec.pool_key.plugin_version;
    node.abi_version = spec.pool_key.abi_version;
    node.contract_version = 1;
    node.adapter_id = adapter_id.empty()
        ? protocol_worker_effective_cache_identity(spec.pool_key)
        : std::move(adapter_id);
    node.adapter_version = spec.pool_key.executable_digest;
    node.dataset_mapping_id = spec.pool_key.environment_fingerprint +
        std::string("|generation:") + std::to_string(spec.pool_key.generation);
    node.input_mode = "memory";
    node.streaming_mode = "none";
    node.outputs.push_back(std::move(output));

    compiler::ExecutionPlan plan;
    plan.id = "protocol-plan";
    plan.graph_id = "protocol-graph";
    plan.version = 1;
    plan.nodes.push_back(std::move(node));
    plan.topological_order.push_back("worker");
    return plan;
}

compiler::ExecutionPlan protocol_direct_input_plan(const ProtocolWorkerRuntimeSpec& spec) {
    auto plan = protocol_plan(spec);

    compiler::PlanPinContract input;
    input.pin_id = spec.input_pin_id;
    input.schema_id = "ProtocolJson";
    input.contract_version = 1;
    input.type_id = "protocol.json";
    plan.nodes.front().inputs.push_back(input);

    compiler::PlanPinContract output;
    output.pin_id = "out";
    output.schema_id = "ProtocolJson";
    output.contract_version = 1;
    output.type_id = "protocol.json";

    compiler::PlanNode producer;
    producer.node_id = "producer";
    producer.manifest_node_id = "MockJsonProducer";
    producer.plugin_id = "example.protocol.producer";
    producer.contract_version = 1;
    producer.outputs.push_back(std::move(output));

    compiler::PlanEdge edge;
    edge.edge_id = "e_payload";
    edge.from_node_id = "producer";
    edge.from_pin_id = "out";
    edge.to_node_id = "worker";
    edge.to_pin_id = spec.input_pin_id;
    edge.schema_id = "ProtocolJson";
    edge.contract_version = 1;
    edge.from_type_id = "protocol.json";
    edge.to_type_id = "protocol.json";
    edge.connection.resolution = compiler::PlanConnectionResolution::kDirectBinding;
    edge.connection.upstream_schema_id = "ProtocolJson";
    edge.connection.downstream_schema_id = "ProtocolJson";

    plan.nodes.insert(plan.nodes.begin(), std::move(producer));
    plan.edges.push_back(std::move(edge));
    plan.topological_order = {"producer", "worker"};
    return plan;
}

std::string attr_or(const provenance::NodeExecutionRecord& node,
                    const std::string& key) {
    const auto it = node.attributes.find(key);
    return it == node.attributes.end() ? std::string{} : it->second;
}

const provenance::NodeExecutionRecord* find_node(
    const provenance::RunSnapshot& snapshot,
    const std::string& node_id) {
    for (const auto& node : snapshot.nodes) {
        if (node.node_id == node_id) return &node;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("process worker v4 keeps a stateful lease for one simulation session",
          "[process][protocol-worker][simulation]") {
    require_worker_available();
    TempRoot temp;
    ProcessPoolManager pool(test_policy());
    auto opened = ProtocolWorkerSimulationSession::open(
        make_v4_runtime_spec(temp.path), pool, "run-1", "node-1",
        R"({"mode":"normal","lhs":0,"rhs":0})");
    REQUIRE(opened.ok());
    auto session = std::move(opened.value());
    const auto process_id = session.activate(
        R"({"mode":"normal","lhs":1,"rhs":2})");
    REQUIRE(process_id.ok());
    CHECK(nlohmann::json::parse(process_id.payload_json).at("result") == 3);
    const auto checkpoint = session.checkpoint();
    REQUIRE(checkpoint.ok());
    CHECK(nlohmann::json::parse(checkpoint.payload_json).at("schema_id") ==
          "mock.state.v1");
    REQUIRE(session.restore(checkpoint.payload_json).ok());
    REQUIRE(session.finalize().ok());
    CHECK_FALSE(session.valid());
    CHECK_FALSE(session.finalize().ok());
}

TEST_CASE("simulation lifecycle commands are rejected for pre-v4 workers",
          "[process][protocol-worker][simulation][defensive]") {
    require_worker_available();
    TempRoot temp;
    ProcessPoolManager pool(test_policy());
    auto opened = ProtocolWorkerSimulationSession::open(
        make_v3_runtime_spec(temp.path), pool, "run-1", "node-1");
    CHECK_FALSE(opened.ok());
}

TEST_CASE("v4 process worker installs as a StatefulExecutor factory",
          "[process][protocol-worker][simulation][stateful]") {
    require_worker_available();
    TempRoot temp;
    ProcessPoolManager pool(test_policy());
    simulation::StatefulExecutorFactoryRegistry registry;
    const auto spec = make_v4_runtime_spec(temp.path);
    REQUIRE(install_protocol_worker_stateful_executor(
        registry, spec, pool, "stateful-run").ok());
    auto executor = registry.create(spec.pool_key.manifest_node_id);
    REQUIRE(executor.ok());
    simulation::SimulationEvent event;
    event.event_id = "activate";
    event.target_node_id = "node";
    event.target_pin_id = "trigger";
    event.time = simulation::SimTime::from_nanoseconds(0).value();
    const std::string payload_text = R"({"mode":"normal","lhs":4,"rhs":5})";
    event.payload.assign(payload_text.begin(), payload_text.end());
    runtime::RunContext context("stateful-run", "worker-v4");
    auto activated = executor.value()->activate(event, context);
    REQUIRE(activated.ok());
    REQUIRE(executor.value()->checkpoint().ok());
    REQUIRE(executor.value()->finalize().ok());
}

TEST_CASE("Protocol worker runtime validates identity and cache facts",
          "[unit][process][protocol_worker]") {
    require_worker_available();
    TempRoot root;

    auto spec = make_runtime_spec(root.path);
    REQUIRE(validate_protocol_worker_runtime_spec(spec).ok());

    const auto identity = protocol_worker_effective_cache_identity(spec.pool_key);
    auto changed_key = spec.pool_key;
    changed_key.generation += 1;
    REQUIRE(identity != protocol_worker_effective_cache_identity(changed_key));

    spec.worker.cache_identity = "different";
    auto invalid = validate_protocol_worker_runtime_spec(spec);
    REQUIRE(invalid.code() == ErrorCode::kInvalidArgument);
    REQUIRE(invalid.field_path() == "cache_identity");
}

TEST_CASE("Protocol worker runtime rejects mismatched spec facts and invalid pins",
          "[unit][process][protocol_worker][defensive]") {
    require_worker_available();
    TempRoot root;
    auto spec = make_runtime_spec(root.path);

    auto invalid = spec;
    invalid.input_pin_id.clear();
    REQUIRE(validate_protocol_worker_runtime_spec(invalid).field_path() == "input_pin_id");

    invalid = spec;
    invalid.output_pin_id.push_back('\0');
    REQUIRE(validate_protocol_worker_runtime_spec(invalid).field_path() == "output_pin_id");

    invalid = spec;
    invalid.worker.protocol_version = "different";
    REQUIRE(validate_protocol_worker_runtime_spec(invalid).code() ==
            ErrorCode::kPluginVersionMismatch);

    invalid = spec;
    invalid.worker.executable_digest = "sha256:different";
    REQUIRE(validate_protocol_worker_runtime_spec(invalid).field_path() == "executable_digest");

    invalid = spec;
    invalid.worker.environment_fingerprint = "env:different";
    REQUIRE(validate_protocol_worker_runtime_spec(invalid).field_path() ==
            "environment_fingerprint");
}

TEST_CASE("Protocol worker runtime rejects unsafe requests before process launch",
          "[unit][process][protocol_worker][defensive]") {
    require_worker_available();
    TempRoot root;
    auto spec = make_runtime_spec(root.path);
    ProtocolWorkerRuntime runtime;
    ProcessPoolManager pool(test_policy());

    auto result = runtime.run(spec, payload({{"lhs", 1}}), "", "run", "worker", &pool);
    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.field_path() == "request_id");

    result = runtime.run(spec, payload({{"lhs", 1}}), "request", "run", "", &pool);
    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.field_path() == "node_id");

    result = runtime.run(spec, ProtocolWorkerPayload{'{'}, "request", "run", "worker", &pool);
    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.code() == ErrorCode::kJsonSyntax);

    result = runtime.run(spec, payload({{"lhs", 1}}), "request", "run", "worker", nullptr);
    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.field_path() == "pool_manager");
}

TEST_CASE("Protocol worker runtime supports pooled and one-shot execution",
          "[unit][process][protocol_worker]") {
    require_worker_available();
    TempRoot root;
    auto spec = make_runtime_spec(root.path);
    ProtocolWorkerRuntime runtime;

    ProcessPoolManager pool(test_policy());
    auto first = runtime.run(spec,
                             payload({{"lhs", 1}, {"rhs", 1}}),
                             "r1",
                             "run-pooled",
                             "worker",
                             &pool);
    REQUIRE(first.ok());
    REQUIRE(nlohmann::json::parse(first.process.payload_json).at("result") == 2);
    REQUIRE_FALSE(first.process.reused_worker);

    auto second = runtime.run(spec,
                              payload({{"lhs", 2}, {"rhs", 3}}),
                              "r2",
                              "run-pooled",
                              "worker",
                              &pool);
    REQUIRE(second.ok());
    REQUIRE(nlohmann::json::parse(second.process.payload_json).at("result") == 5);
    REQUIRE(second.process.reused_worker);

    auto attrs = protocol_worker_snapshot_attributes(spec, second.process, second.pooled);
    REQUIRE(attrs.at("process.pool.enabled") == "true");
    REQUIRE(attrs.at("process.worker.executable_digest") == "sha256:test-worker");
    REQUIRE(attrs.at("process.worker.environment_fingerprint") == "env:empty");
    REQUIRE(attrs.at("process.worker.reused") == "true");

    auto one_shot_spec = spec;
    one_shot_spec.use_pool = false;
    auto one_shot = runtime.run(one_shot_spec,
                                payload({{"lhs", 4}, {"rhs", 6}}),
                                "one-shot",
                                "run-one-shot",
                                "worker",
                                nullptr);
    REQUIRE(one_shot.ok());
    REQUIRE(nlohmann::json::parse(one_shot.process.payload_json).at("result") == 10);
    auto one_shot_attrs =
        protocol_worker_snapshot_attributes(one_shot_spec, one_shot.process, one_shot.pooled);
    REQUIRE(one_shot_attrs.at("process.pool.enabled") == "false");
}

TEST_CASE("Protocol worker executor records pool facts in RunSnapshot",
          "[unit][process][protocol_worker][runtime][snapshot]") {
    require_worker_available();
    TempRoot root;
    auto spec = make_runtime_spec(root.path);
    ProcessPoolManager pool(test_policy());

    runtime::NodeExecutorRegistry registry;
    ProtocolWorkerRuntimeOptions options;
    options.pool_manager = &pool;
    options.specs_by_node_id.emplace("worker", spec);
    options.default_inputs_by_node_id.emplace(
        "worker", payload({{"lhs", 8}, {"rhs", 9}}));
    REQUIRE(install_protocol_worker_node_executor(registry, std::move(options)).ok());

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    auto plan = protocol_plan(spec);

    const auto snapshot_path = root.path / "protocol_snapshot.json";
    const auto trace_path = root.path / "protocol_trace.ootrace";
    runtime::RunContext context("protocol-run-1", "Protocol Worker");
    context.set_run_snapshot_path(snapshot_path);
    openocean::trace::TraceSessionConfig trace_config;
    trace_config.output_path = trace_path;
    context.set_trace_recorder(
        std::make_shared<openocean::trace::TraceRecorder>(trace_config));

    const auto result = executor.execute(plan, context);
    REQUIRE(result.all_succeeded);
    REQUIRE(context.has_data("worker", "output", "ProtocolJson", "protocol.json"));
    const auto out = context.get_data("worker", "output", "ProtocolJson", "protocol.json");
    REQUIRE(nlohmann::json::parse(std::string(out.begin(), out.end())).at("result") == 17);

    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    REQUIRE(snapshot.ok());
    const auto* node = find_node(snapshot.value(), "worker");
    REQUIRE(node != nullptr);
    REQUIRE(node->completed);
    REQUIRE(attr_or(*node, "process.pool.enabled") == "true");
    REQUIRE(attr_or(*node, "process.pool.generation") == "7");
    REQUIRE(attr_or(*node, "process.worker.executable_digest") == "sha256:test-worker");
    REQUIRE(attr_or(*node, "process.worker.environment_fingerprint") == "env:empty");
    REQUIRE_FALSE(attr_or(*node, "process.worker.pid").empty());
    REQUIRE(attr_or(*node, "data_plane.worker.plugin_id") == spec.pool_key.plugin_id);
    REQUIRE(attr_or(*node, "data_plane.worker.executable_digest") ==
            spec.pool_key.executable_digest);
    REQUIRE(attr_or(*node, "data_plane.cache_identity_fragment").find("xxh256:") == 0);
    REQUIRE(context.finalize_trace().ok());
    const auto trace = openocean::trace::read_trace_artifact(trace_path);
    REQUIRE(trace.ok());
    REQUIRE(std::any_of(trace.value().events.begin(), trace.value().events.end(),
                        [](const auto& event) {
                            return event.channel == openocean::trace::TraceChannel::kProcess &&
                                   event.name == "process.worker.requested";
                        }));
    REQUIRE(std::any_of(trace.value().events.begin(), trace.value().events.end(),
                        [](const auto& event) {
                            return event.channel == openocean::trace::TraceChannel::kProcess &&
                                   event.name == "process.worker.completed";
                        }));

    const auto second_snapshot_path = root.path / "protocol_snapshot_2.json";
    runtime::RunContext second_context("protocol-run-2", "Protocol Worker");
    second_context.set_run_snapshot_path(second_snapshot_path);
    const auto second_result = executor.execute(plan, second_context);
    REQUIRE(second_result.all_succeeded);
    auto second_snapshot = writer.read_json(second_snapshot_path);
    REQUIRE(second_snapshot.ok());
    const auto* second_node = find_node(second_snapshot.value(), "worker");
    REQUIRE(second_node != nullptr);
    REQUIRE(attr_or(*second_node, "process.worker.reused") == "true");
}

TEST_CASE("Protocol worker executor publishes bounded worker console diagnostics",
          "[unit][process][protocol_worker][runtime][diagnostics]") {
    require_worker_available();
    TempRoot root;
    auto spec = make_runtime_spec(root.path);
    ProcessPoolManager pool(test_policy());

    runtime::NodeExecutorRegistry registry;
    ProtocolWorkerRuntimeOptions options;
    options.pool_manager = &pool;
    options.specs_by_node_id.emplace("worker", spec);
    options.default_inputs_by_node_id.emplace(
        "worker", payload({{"mode", "console_diagnostics"}}));
    REQUIRE(install_protocol_worker_node_executor(registry, std::move(options)).ok());

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    runtime::RunContext context("protocol-console-run", "Protocol Worker Console");
    const auto result = executor.execute(protocol_plan(spec), context);
    REQUIRE(result.all_succeeded);

    const auto diagnostics = context.diagnostic_sink().collect_all();
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.code == "OO-PROCESS-WORKER-CONSOLE-001" &&
               diagnostic.severity == diagnostics::Severity::kInfo &&
               diagnostic.node_id == "worker" &&
               diagnostic.message == "OOB calculation finished in 74 milliseconds";
    }));
}

TEST_CASE("Protocol worker executor records file export facts in node provenance",
          "[unit][process][protocol_worker][runtime][snapshot]") {
    require_worker_available();
    TempRoot root;
    auto spec = make_runtime_spec(root.path);
    ProcessPoolManager pool(test_policy());

    runtime::NodeExecutorRegistry registry;
    ProtocolWorkerRuntimeOptions options;
    options.pool_manager = &pool;
    options.specs_by_node_id.emplace("worker", spec);
    options.default_inputs_by_node_id.emplace(
        "worker", payload({{"mode", "export_record"}}));
    REQUIRE(install_protocol_worker_node_executor(registry, std::move(options)).ok());

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    runtime::RunContext context("protocol-export-run", "Protocol Worker Export");
    REQUIRE(executor.execute(protocol_plan(spec), context).all_succeeded);

    const auto attributes = context.node_provenance_attributes("worker");
    REQUIRE(attributes.at("process.worker.output.export.relative_path") ==
            "results/oob-output.shd");
    REQUIRE(attributes.at("process.worker.output.export.bytes") == "4092088");
    REQUIRE(attributes.at("process.worker.output.export.sha256") ==
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
}

TEST_CASE("Protocol worker executor overlays materialized inputs on default payload",
          "[unit][process][protocol_worker][runtime][field-level]") {
    require_worker_available();
    TempRoot root;
    auto spec = make_runtime_spec(root.path);
    ProcessPoolManager pool(test_policy());

    runtime::NodeExecutorRegistry registry;
    ProtocolWorkerRuntimeOptions options;
    options.pool_manager = &pool;
    options.specs_by_node_id.emplace("worker", spec);
    options.default_input_payload = payload({
        {"lhs", 8},
        {"rhs", 99},
        {"metadata", {{"source", "node-default"}}},
    });
    REQUIRE(install_protocol_worker_node_executor(registry, std::move(options)).ok());
    REQUIRE(registry.register_executor("MockJsonProducer", [](const compiler::PlanNode& node,
                                                              runtime::RunContext& context) {
        context.put_data(node.node_id,
                         "out",
                         "ProtocolJson",
                         "protocol.json",
                         payload({{"rhs", 3}}));
    }));

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    auto plan = protocol_direct_input_plan(spec);

    runtime::RunContext context("protocol-run-overlay", "Protocol Worker Field Overlay");
    const auto result = executor.execute(plan, context);

    REQUIRE(result.all_succeeded);
    REQUIRE(context.has_data("worker", "output", "ProtocolJson", "protocol.json"));
    const auto out = context.get_data("worker", "output", "ProtocolJson", "protocol.json");
    REQUIRE(nlohmann::json::parse(std::string(out.begin(), out.end())).at("result") == 11);
}

TEST_CASE("Protocol worker executor records Stable ABI envelope facts in RunSnapshot",
          "[unit][process][protocol_worker][runtime][snapshot][stable_abi]") {
    require_worker_available();
    TempRoot root;
    auto spec = make_v3_runtime_spec(root.path, 31);
    ProcessPoolManager pool(test_policy());

    const auto schema = stable_sum_schema();
    auto envelope = wire::make_inline_payload_envelope(
        schema,
        "SumRequest",
        R"({"lhs":1.0,"rhs":1.0})");
    REQUIRE(envelope.ok());
    const auto envelope_json = nlohmann::json::parse(
        wire::payload_envelope_to_json(envelope.value()));

    runtime::NodeExecutorRegistry registry;
    ProtocolWorkerRuntimeOptions options;
    options.pool_manager = &pool;
    options.specs_by_node_id.emplace("worker", spec);
    options.default_inputs_by_node_id.emplace(
        "worker",
        payload({{"mode", "stable_envelope"}, {"envelope", envelope_json}}));
    REQUIRE(install_protocol_worker_node_executor(registry, std::move(options)).ok());

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    auto plan = protocol_plan(spec);

    const auto snapshot_path = root.path / "protocol_stable_snapshot.json";
    runtime::RunContext context("protocol-run-stable", "Protocol Worker Stable ABI");
    context.set_run_snapshot_path(snapshot_path);

    const auto result = executor.execute(plan, context);
    REQUIRE(result.all_succeeded);

    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    REQUIRE(snapshot.ok());
    const auto* node = find_node(snapshot.value(), "worker");
    REQUIRE(node != nullptr);
    REQUIRE(attr_or(*node, "process.worker.protocol") == kProcessWorkerProtocolV3);
    REQUIRE(attr_or(*node, "process.worker.output.stable_abi_version") ==
            wire::kStableAbiVersion);
    REQUIRE(attr_or(*node, "process.worker.output.encoding") ==
            wire::kStablePayloadEncoding);
    REQUIRE(attr_or(*node, "process.worker.output.schema_id") == schema.schema_id);
    REQUIRE(attr_or(*node, "process.worker.output.interface_hash") ==
            wire::interface_hash_for_schema(schema));
    REQUIRE(attr_or(*node, "process.worker.output.payload_digest") ==
            wire::payload_digest_for_bytes(envelope.value().inline_payload));
    REQUIRE(attr_or(*node, "data_plane.output.envelope.schema_id") == schema.schema_id);
    REQUIRE(attr_or(*node, "data_plane.output.envelope.interface_hash") ==
            wire::interface_hash_for_schema(schema));
    REQUIRE(attr_or(*node, "data_plane.cache_identity_fragment").find("xxh256:") == 0);
}

TEST_CASE("Protocol worker executor rejects cache identity drift",
          "[unit][process][protocol_worker][runtime][defensive]") {
    require_worker_available();
    TempRoot root;
    auto spec = make_runtime_spec(root.path);
    ProcessPoolManager pool(test_policy());

    runtime::NodeExecutorRegistry registry;
    ProtocolWorkerRuntimeOptions options;
    options.pool_manager = &pool;
    options.specs_by_node_id.emplace("worker", spec);
    REQUIRE(install_protocol_worker_node_executor(registry, std::move(options)).ok());

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    auto plan = protocol_plan(spec, "wrong-cache-identity");

    runtime::RunContext context("protocol-run-bad", "Protocol Worker");
    const auto result = executor.execute(plan, context);
    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(result.failed == 1);

    const auto diagnostics = context.diagnostic_sink().collect_all();
    bool saw_protocol_diagnostic = false;
    for (const auto& diagnostic : diagnostics) {
        if (diagnostic.code == "OO-PROCESS-WORKER-SPEC-001" &&
            diagnostic.field_path == "adapter_id") {
            saw_protocol_diagnostic = true;
        }
    }
    REQUIRE(saw_protocol_diagnostic);
}

TEST_CASE("Protocol worker executor installer rejects invalid registration",
          "[unit][process][protocol_worker][runtime][defensive]") {
    runtime::NodeExecutorRegistry registry;
    ProtocolWorkerRuntimeOptions options;
    options.default_manifest_node_id.clear();
    REQUIRE_FALSE(install_protocol_worker_node_executor(registry, std::move(options)).ok());

    REQUIRE(registry.register_executor(std::string(kProtocolWorkerManifestNodeId),
                                       [](const compiler::PlanNode&, runtime::RunContext&) {}));
    ProtocolWorkerRuntimeOptions duplicate;
    REQUIRE_FALSE(install_protocol_worker_node_executor(registry, std::move(duplicate)).ok());
}

TEST_CASE("Protocol worker executor reports missing specs and mismatched plan facts",
          "[unit][process][protocol_worker][runtime][defensive]") {
    require_worker_available();
    TempRoot root;
    auto spec = make_runtime_spec(root.path);
    ProcessPoolManager pool(test_policy());

    auto run_with = [&](ProtocolWorkerRuntimeOptions options,
                        compiler::ExecutionPlan plan,
                        std::string expected_code,
                        std::string expected_field) {
        runtime::NodeExecutorRegistry registry;
        options.pool_manager = &pool;
        REQUIRE(install_protocol_worker_node_executor(registry, std::move(options)).ok());

        runtime::DAGExecutor executor;
        executor.set_node_executor_registry(&registry);
        runtime::RunContext context("protocol-run-defensive", "Protocol Worker Defensive");
        const auto result = executor.execute(plan, context);
        REQUIRE_FALSE(result.all_succeeded);
        const auto diagnostics = context.diagnostic_sink().collect_all();
        bool found = false;
        for (const auto& diagnostic : diagnostics) {
            if (diagnostic.code == expected_code &&
                (expected_field.empty() || diagnostic.field_path == expected_field)) {
                found = true;
            }
        }
        const std::string first_message =
            diagnostics.empty() ? std::string{} : diagnostics.front().message;
        INFO(first_message);
        REQUIRE(found);
    };

    run_with(ProtocolWorkerRuntimeOptions{},
             protocol_plan(spec),
             "OO-PROCESS-WORKER-SPEC-001",
             "protocol_worker_spec");

    auto manifest_mismatch = spec;
    manifest_mismatch.pool_key.manifest_node_id = "Process.Other";
    ProtocolWorkerRuntimeOptions manifest_options;
    manifest_options.specs_by_node_id.emplace("worker", manifest_mismatch);
    run_with(std::move(manifest_options),
             protocol_plan(spec),
             "OO-PROCESS-WORKER-SPEC-001",
             "manifest_node_id");

    auto plan_version_mismatch = protocol_plan(spec);
    plan_version_mismatch.nodes[0].plugin_version = "2.0.0";
    ProtocolWorkerRuntimeOptions version_options;
    version_options.specs_by_node_id.emplace("worker", spec);
    run_with(std::move(version_options),
             std::move(plan_version_mismatch),
             "OO-PROCESS-WORKER-SPEC-001",
             "version");

    auto missing_output = protocol_plan(spec);
    missing_output.nodes[0].outputs.clear();
    ProtocolWorkerRuntimeOptions output_options;
    output_options.specs_by_node_id.emplace("worker", spec);
    run_with(std::move(output_options),
             std::move(missing_output),
             "OO-PROCESS-WORKER-SPEC-001",
             "output_pin_id");
}

TEST_CASE("Protocol worker executor validates input pin shape and bindings",
          "[unit][process][protocol_worker][runtime][defensive]") {
    require_worker_available();
    TempRoot root;
    auto spec = make_runtime_spec(root.path);
    ProcessPoolManager pool(test_policy());

    auto base_options = [&] {
        ProtocolWorkerRuntimeOptions options;
        options.pool_manager = &pool;
        options.specs_by_node_id.emplace("worker", spec);
        return options;
    };

    auto run_plan_expect = [&](compiler::ExecutionPlan plan,
                               std::string expected_field) {
        runtime::NodeExecutorRegistry registry;
        REQUIRE(install_protocol_worker_node_executor(registry, base_options()).ok());
        runtime::DAGExecutor executor;
        executor.set_node_executor_registry(&registry);
        runtime::RunContext context("protocol-run-inputs", "Protocol Worker Inputs");
        const auto result = executor.execute(plan, context);
        REQUIRE_FALSE(result.all_succeeded);
        const auto diagnostics = context.diagnostic_sink().collect_all();
        REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [&](const auto& diagnostic) {
            return diagnostic.code == "OO-PROCESS-WORKER-SPEC-001" &&
                   diagnostic.field_path == expected_field;
        }));
    };

    compiler::PlanPinContract input;
    input.pin_id = "input";
    input.schema_id = "ProtocolJson";
    input.contract_version = 1;
    input.type_id = "protocol.json";

    auto two_inputs = protocol_plan(spec);
    two_inputs.nodes[0].inputs = {input, input};
    two_inputs.nodes[0].inputs[1].pin_id = "other";
    run_plan_expect(std::move(two_inputs), "inputs");

    auto wrong_pin = protocol_plan(spec);
    wrong_pin.nodes[0].inputs = {input};
    wrong_pin.nodes[0].inputs[0].pin_id = "wrong";
    run_plan_expect(std::move(wrong_pin), "input_pin_id");

    SECTION("exec socket remains on the Framework control plane") {
        auto plan = protocol_plan(spec);
        compiler::PlanPinContract exec;
        exec.pin_id = "in";
        exec.kind = blueprint::PinKind::kExec;
        plan.nodes[0].inputs = {exec, input};

        auto options = base_options();
        options.default_inputs_by_node_id.emplace(
            "worker", payload(nlohmann::json{{"lhs", 1}, {"rhs", 1}}));
        runtime::NodeExecutorRegistry exec_registry;
        REQUIRE(install_protocol_worker_node_executor(exec_registry, options).ok());
        runtime::DAGExecutor exec_executor;
        exec_executor.set_node_executor_registry(&exec_registry);
        runtime::RunContext exec_context(
            "protocol-run-exec-input", "Protocol Worker Exec Input");

        const auto exec_result = exec_executor.execute(plan, exec_context);

        REQUIRE(exec_result.all_succeeded);
        REQUIRE(exec_context.has_data(
            "worker", "output", "ProtocolJson", "protocol.json"));
    }

    runtime::NodeExecutorRegistry registry;
    REQUIRE(install_protocol_worker_node_executor(registry, base_options()).ok());
    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    auto missing_binding = protocol_plan(spec);
    missing_binding.nodes[0].inputs = {input};
    runtime::RunContext context("protocol-run-missing-binding", "Protocol Worker Missing Binding");
    const auto result = executor.execute(missing_binding, context);
    REQUIRE_FALSE(result.all_succeeded);
    const auto diagnostics = context.diagnostic_sink().collect_all();
    REQUIRE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
        return diagnostic.code == "OO-PROCESS-WORKER-001" &&
               diagnostic.field_path == "edges";
    }));
}

TEST_CASE("Simulation session carries cancellation into activation", "[process][protocol-worker][simulation][cancellation]") {
    require_worker_available();
    TempRoot temp;
    auto budget = std::make_shared<ProcessWorkerBudget>(1);
    ProcessPoolManager pool(test_policy(), budget);
    auto spec = make_v4_runtime_spec(temp.path);
    spec.worker.run_timeout = 10s;
    concurrency::CancellationTokenSource cancelled;
    auto opened = ProtocolWorkerSimulationSession::open(spec, pool, "run", "node", "{}", cancelled.token());
    REQUIRE(opened.ok());
    std::jthread trigger([&] { std::this_thread::sleep_for(100ms); cancelled.cancel(); });
    const auto start = std::chrono::steady_clock::now();
    auto result = opened.value().activate(R"({"mode":"sleep","ms":5000})");
    CHECK(result.status.code() == ErrorCode::kCancelled);
    CHECK(result.worker_destroyed);
    CHECK(std::chrono::steady_clock::now() - start < 1s);
    CHECK(budget->stats().active_workers == 0);
}

TEST_CASE("Stateful factory propagates RunContext cancellation", "[process][protocol-worker][simulation][cancellation]") {
    require_worker_available();
    TempRoot temp;
    ProcessPoolManager pool(test_policy());
    auto spec = make_v4_runtime_spec(temp.path);
    spec.worker.run_timeout = 10s;
    simulation::StatefulExecutorFactoryRegistry registry;
    REQUIRE(install_protocol_worker_stateful_executor(registry, spec, pool, "run").ok());
    auto executor = registry.create(spec.pool_key.manifest_node_id);
    REQUIRE(executor.ok());
    runtime::RunContext context("run", "simulation");
    simulation::SimulationEvent event;
    const std::string payload = R"({"mode":"sleep","ms":5000})";
    event.payload.assign(payload.begin(), payload.end());
    std::jthread trigger([&] { std::this_thread::sleep_for(100ms); context.request_cancel(); });
    auto activated = executor.value()->activate(event, context);
    CHECK(activated.status().code() == ErrorCode::kCancelled);
    CHECK(pool.worker_budget()->stats().active_workers == 0);
}

TEST_CASE("Protocol one-shot execution shares its caller's worker budget", "[process][protocol-worker][worker-budget]") {
    require_worker_available();
    TempRoot temp;
    auto budget = std::make_shared<ProcessWorkerBudget>(1);
    ProcessPoolManager pool(test_policy(), budget);
    auto held = budget->acquire(budget.get(), std::chrono::steady_clock::now() + 1s);
    REQUIRE(held.ok());
    auto spec = make_runtime_spec(temp.path);
    spec.use_pool = false;
    concurrency::CancellationTokenSource cancelled;
    auto waiting = std::async(std::launch::async, [&] {
        return ProtocolWorkerRuntime{}.run(spec, {'{', '}'}, "request", "run", "node", &pool, cancelled.token());
    });
    CHECK(waiting.wait_for(100ms) == std::future_status::timeout);
    cancelled.cancel();
    CHECK(waiting.get().status.code() == ErrorCode::kCancelled);
    CHECK(budget->stats().active_workers == 1);
    CHECK(budget->stats().peak_workers == 1);
}
