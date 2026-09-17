#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <system_error>
#include <thread>
#include <type_traits>
#include <variant>
#include <vector>

#include "../../../src/app/engine/preparation.hpp"
#include "../../../src/app/engine/prepare_run.hpp"
#include "../../../src/app/engine/run_resources.hpp"
#include "openocean/api/runner.hpp"
#include "openocean/concurrency/thread_pool.hpp"
#include "openocean/contracts/field_binding.hpp"
#include "openocean/contracts/payload_schema.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/resource/resource_manager.hpp"
#include "openocean/trace/trace_recorder.hpp"

using namespace openocean;
using namespace openocean::api;

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_runner_api_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

blueprint::Pin graph_pin(std::string id, blueprint::PinDirection direction, std::string schema_id,
                         std::string type_id) {
    blueprint::Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = direction;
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
    node.plugin_id = "openocean.runner.test";
    node.contract_version = 1;
    return node;
}

blueprint::Edge graph_edge(std::string id, std::string from_node_id, std::string from_pin_id,
                           std::string to_node_id, std::string to_pin_id) {
    blueprint::Edge edge;
    edge.id = std::move(id);
    edge.from_node_id = std::move(from_node_id);
    edge.from_pin_id = std::move(from_pin_id);
    edge.to_node_id = std::move(to_node_id);
    edge.to_pin_id = std::move(to_pin_id);
    edge.kind = blueprint::EdgeKind::kData;
    return edge;
}

contracts::FieldSchema field(std::string id, contracts::PayloadValueType type,
                             bool required = true) {
    contracts::FieldSchema schema;
    schema.id = std::move(id);
    schema.type = type;
    schema.required = required;
    return schema;
}

contracts::PayloadSchema payload_schema(std::string schema_id,
                                        std::vector<contracts::FieldSchema> fields) {
    contracts::PayloadSchema schema;
    schema.schema_id = std::move(schema_id);
    schema.schema_version = "1.0.0";
    schema.fields = std::move(fields);
    return schema;
}

contracts::PayloadSchema arithmetic_request_schema() {
    return payload_schema("example.arithmetic.sum_request.v1",
                          {
                              field("lhs", contracts::PayloadValueType::kInt64),
                              field("rhs", contracts::PayloadValueType::kInt64),
                          });
}

contracts::PayloadSchema arithmetic_result_schema() {
    return payload_schema("example.arithmetic.sum_result.v1",
                          {
                              field("sum", contracts::PayloadValueType::kInt64),
                          });
}

compiler::CompileOptions runner_compile_options(
    std::vector<contracts::PayloadSchema> schemas = {}) {
    compiler::CompileOptions options;
    options.require_registered_pin_types = false;
    options.require_external_input_adapters = false;
    options.enforce_streaming_contracts = false;
    options.enforce_payload_contracts = !schemas.empty();
    options.payload_schemas = std::move(schemas);
    return options;
}

blueprint::Graph arithmetic_graph() {
    blueprint::Graph graph;
    graph.id = "runner_arithmetic_graph";
    graph.metadata.name = "Runner arithmetic graph";
    graph.metadata.version = 1;

    auto literal = graph_node("literal_pair", "ExampleLiteralPair");
    literal.outputs.push_back(graph_pin("out", blueprint::PinDirection::kOutput,
                                        "example.arithmetic.sum_request.v1",
                                        "example.arithmetic.SumRequest"));

    auto adder = graph_node("adder", "ExampleAdder");
    adder.inputs.push_back(graph_pin("in", blueprint::PinDirection::kInput,
                                     "example.arithmetic.sum_request.v1",
                                     "example.arithmetic.SumRequest"));
    adder.outputs.push_back(graph_pin("out", blueprint::PinDirection::kOutput,
                                      "example.arithmetic.sum_result.v1",
                                      "example.arithmetic.SumResult"));

    REQUIRE(graph.add_node(std::move(literal)));
    REQUIRE(graph.add_node(std::move(adder)));
    REQUIRE(graph.add_edge(graph_edge("e_request", "literal_pair", "out", "adder", "in")));
    return graph;
}

runtime::RunContext::DataPayload json_payload(const nlohmann::json& json) {
    const auto text = json.dump();
    return runtime::RunContext::DataPayload(text.begin(), text.end());
}

std::string payload_text(const runtime::RunContext::DataPayload& payload) {
    return std::string(payload.begin(), payload.end());
}

runtime::NodeExecutorRegistry arithmetic_registry(
    std::int64_t* observed_sum = nullptr,
    std::chrono::milliseconds execution_delay = std::chrono::milliseconds{0}) {
    runtime::NodeExecutorRegistry registry;
    const bool literal_registered = registry.register_executor(
        "ExampleLiteralPair", [](const compiler::PlanNode& node, runtime::RunContext& ctx) {
            ctx.put_data(node.node_id, "out", "example.arithmetic.sum_request.v1",
                         "example.arithmetic.SumRequest", json_payload({{"lhs", 1}, {"rhs", 1}}));
        });
    REQUIRE(literal_registered);

    const bool adder_registered = registry.register_executor(
        "ExampleAdder",
        [observed_sum, execution_delay](const compiler::PlanNode& node, runtime::RunContext& ctx) {
            if (!ctx.has_data(node.node_id, "in", "example.arithmetic.sum_request.v1",
                              "example.arithmetic.SumRequest")) {
                throw std::runtime_error("missing arithmetic input");
            }
            const auto payload =
                ctx.get_data(node.node_id, "in", "example.arithmetic.sum_request.v1",
                             "example.arithmetic.SumRequest");
            const auto request = nlohmann::json::parse(payload_text(payload));
            const auto sum =
                request.at("lhs").get<std::int64_t>() + request.at("rhs").get<std::int64_t>();
            if (execution_delay.count() > 0) std::this_thread::sleep_for(execution_delay);
            if (observed_sum != nullptr) *observed_sum = sum;
            ctx.put_data(node.node_id, "out", "example.arithmetic.sum_result.v1",
                         "example.arithmetic.SumResult", json_payload({{"sum", sum}}));
        });
    REQUIRE(adder_registered);
    return registry;
}

RunnerRequest arithmetic_request(const runtime::NodeExecutorRegistry* registry,
                                 std::filesystem::path cache_root = {},
                                 std::filesystem::path snapshot_path = {}) {
    RunnerRequest request;
    request.graph = arithmetic_graph();
    request.compile_options = runner_compile_options({
        arithmetic_request_schema(),
        arithmetic_result_schema(),
    });
    request.run_id = "run-runner-arithmetic";
    request.workflow_name = "runner-arithmetic";
    request.cache_root = std::move(cache_root);
    request.snapshot_path = std::move(snapshot_path);
    request.node_executors = registry;
    return request;
}

bool has_code(const std::vector<diagnostics::Diagnostic>& diagnostics, std::string_view code) {
    return std::any_of(diagnostics.begin(), diagnostics.end(),
                       [&](const auto& diagnostic) { return diagnostic.code == code; });
}

const provenance::NodeExecutionRecord* find_snapshot_node(const provenance::RunSnapshot& snapshot,
                                                          std::string_view node_id) {
    for (const auto& node : snapshot.nodes) {
        if (node.node_id == node_id) return &node;
    }
    return nullptr;
}

void write_paused_snapshot(const std::filesystem::path& path,
                           std::string graph_id = "runner_arithmetic_graph",
                           std::string plan_id = {}, std::string node_id = "literal_pair",
                           bool completed = true,
                           std::map<std::string, std::string> attributes = {}) {
    provenance::RunSnapshot snapshot;
    snapshot.metadata.run_id = "paused-source";
    snapshot.metadata.graph_id = std::move(graph_id);
    snapshot.metadata.plan_id = std::move(plan_id);
    snapshot.metadata.workflow_name = "paused-workflow";
    snapshot.metadata.outcome = provenance::RunOutcome::kPaused;
    snapshot.attributes = std::move(attributes);

    provenance::NodeExecutionRecord node;
    node.task_id = 1;
    node.node_id = std::move(node_id);
    node.completed = completed;
    node.attributes["lifecycle.state"] = completed ? "succeeded" : "failed";
    snapshot.nodes.push_back(std::move(node));

    provenance::ProvenanceWriter writer;
    REQUIRE(writer.write_json(snapshot, path).ok());
}

contracts::MappingOperation mapping_op(contracts::MappingOperationKind kind,
                                       std::string argument = {}) {
    contracts::MappingOperation op;
    op.kind = kind;
    op.argument = std::move(argument);
    return op;
}

contracts::FieldBinding upstream_binding(std::string target_field, std::string source_field_path,
                                         std::vector<contracts::MappingOperation> operations = {}) {
    contracts::FieldBinding binding;
    binding.target_field = std::move(target_field);
    binding.source =
        contracts::BindingSource::upstream_field("producer", std::move(source_field_path));
    binding.mapping.operations = std::move(operations);
    return binding;
}

contracts::FieldBinding fixed_binding(std::string target_field, std::string value) {
    contracts::FieldBinding binding;
    binding.target_field = std::move(target_field);
    binding.source = contracts::BindingSource::fixed_value(std::move(value));
    return binding;
}

contracts::PayloadSchema mapping_source_schema() {
    return payload_schema("vendor.source.v1",
                          {
                              field("receiver", contracts::PayloadValueType::kJson),
                          });
}

contracts::PayloadSchema mapping_consumer_schema() {
    return payload_schema("vendor.consumer.v1",
                          {
                              field("selected_channel", contracts::PayloadValueType::kFloat64),
                              field("fallback_threshold", contracts::PayloadValueType::kFloat64),
                              field("fixed_label", contracts::PayloadValueType::kString),
                          });
}

blueprint::Graph mapping_graph() {
    blueprint::Graph graph;
    graph.id = "runner_m16_mapping_graph";
    graph.metadata.name = "Runner M16 mapping graph";
    graph.metadata.version = 1;

    auto producer = graph_node("producer", "PayloadProducer");
    producer.outputs.push_back(
        graph_pin("out", blueprint::PinDirection::kOutput, "vendor.source.v1", "m13.source"));

    auto consumer = graph_node("consumer", "PayloadConsumer");
    consumer.inputs.push_back(
        graph_pin("in", blueprint::PinDirection::kInput, "vendor.consumer.v1", "m13.consumer"));

    auto edge = graph_edge("e_payload", "producer", "out", "consumer", "in");
    edge.field_bindings = {
        upstream_binding("selected_channel", "receiver.channels",
                         {
                             mapping_op(contracts::MappingOperationKind::kSelect, "1"),
                             mapping_op(contracts::MappingOperationKind::kScale, "2.0"),
                             mapping_op(contracts::MappingOperationKind::kOffset, "1.0"),
                         }),
        upstream_binding("fallback_threshold", "receiver.missing_threshold",
                         {mapping_op(contracts::MappingOperationKind::kDefaultValue, "12.5")}),
        fixed_binding("fixed_label", "\"static\""),
    };

    REQUIRE(graph.add_node(std::move(producer)));
    REQUIRE(graph.add_node(std::move(consumer)));
    REQUIRE(graph.add_edge(std::move(edge)));
    return graph;
}

runtime::NodeExecutorRegistry mapping_registry(double* selected_channel = nullptr) {
    runtime::NodeExecutorRegistry registry;
    const bool producer_registered = registry.register_executor(
        "PayloadProducer", [](const compiler::PlanNode& node, runtime::RunContext& ctx) {
            ctx.put_data(
                node.node_id, "out", "vendor.source.v1", "m13.source",
                json_payload({{"receiver", {{"channels", nlohmann::json::array({10.0, 20.0})}}}}));
        });
    REQUIRE(producer_registered);

    const bool consumer_registered = registry.register_executor(
        "PayloadConsumer",
        [selected_channel](const compiler::PlanNode& node, runtime::RunContext& ctx) {
            if (!ctx.has_data(node.node_id, "in", "vendor.consumer.v1", "m13.consumer")) {
                throw std::runtime_error("missing mapped payload");
            }
            const auto payload =
                ctx.get_data(node.node_id, "in", "vendor.consumer.v1", "m13.consumer");
            const auto input = nlohmann::json::parse(payload_text(payload));
            if (selected_channel != nullptr) {
                *selected_channel = input.at("selected_channel").get<double>();
            }
            if (input.at("fallback_threshold").get<double>() != 12.5) {
                throw std::runtime_error("unexpected fallback_threshold");
            }
            if (input.at("fixed_label").get<std::string>() != "static") {
                throw std::runtime_error("unexpected fixed_label");
            }
        });
    REQUIRE(consumer_registered);
    return registry;
}

}  // namespace

TEST_CASE("Runner API: default run request is rejected defensively",
          "[unit][runner][m17][defensive]") {
    Runner runner;
    const RunnerRequest request;

    auto result = runner.run(request);

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.stage == RunnerStage::kRequestValidation);
    REQUIRE(result.status == RunnerStatus::kInvalidRequest);
    REQUIRE(has_code(result.diagnostics, "OO-RUNNER-REQUEST-001"));
    REQUIRE(has_code(result.diagnostics, "OO-RUNNER-REQUEST-002"));
    REQUIRE(has_code(result.diagnostics, "OO-RUNNER-REQUEST-003"));
}

TEST_CASE("Runner API: enum strings and type registry setter are stable",
          "[unit][runner][m17][defensive]") {
    REQUIRE(to_string(RunnerStage::kNone) == "none");
    REQUIRE(to_string(RunnerStage::kRequestValidation) == "request_validation");
    REQUIRE(to_string(RunnerStage::kCompile) == "compile");
    REQUIRE(to_string(RunnerStage::kRuntime) == "runtime");
    REQUIRE(to_string(RunnerStage::kSnapshot) == "snapshot");
    REQUIRE(to_string(RunnerStage::kTrace) == "trace");
    REQUIRE(to_string(RunnerStage::kComplete) == "complete");

    REQUIRE(to_string(RunnerStatus::kUnknown) == "unknown");
    REQUIRE(to_string(RunnerStatus::kSucceeded) == "succeeded");
    REQUIRE(to_string(RunnerStatus::kInvalidRequest) == "invalid_request");
    REQUIRE(to_string(RunnerStatus::kCompileFailed) == "compile_failed");
    REQUIRE(to_string(RunnerStatus::kRuntimeFailed) == "runtime_failed");
    REQUIRE(to_string(RunnerStatus::kSnapshotFailed) == "snapshot_failed");
    REQUIRE(to_string(RunnerStatus::kTraceFailed) == "trace_failed");

    Runner runner;
    types::TypeRegistry registry;
    types::PinType type;
    type.id = "runner.test.type";
    type.schema_id = "runner.test.schema";
    type.contract_version = 1;
    REQUIRE(registry.register_type(type).ok());
    runner.set_type_registry(std::move(registry));
    REQUIRE(runner.type_registry().find_type("runner.test.type") != nullptr);
}

void run_trace_overhead_fixture(bool trace_enabled) {
    TempRoot temp;
    auto registry = arithmetic_registry(nullptr, std::chrono::milliseconds{200});
    auto request = arithmetic_request(&registry, temp.path / "cache", temp.path / "snapshot.json");
    request.run_id = trace_enabled ? "trace-overhead-enabled" : "trace-overhead-disabled";
    if (trace_enabled) {
        request.trace_config = trace::TraceSessionConfig{};
        request.trace_config->output_path = temp.path / "benchmark.ootrace";
    }
    Runner runner;
    const auto result = runner.run(request);
    REQUIRE(result.ok());
    REQUIRE(result.trace_summary.has_value() == trace_enabled);
}

TEST_CASE("Runner API: trace artifact and RunSnapshot facts stay linked", "[unit][runner][trace]") {
    TempRoot temp;
    auto registry = arithmetic_registry();
    const auto snapshot_path = temp.path / "trace-snapshot.json";
    const auto trace_path = temp.path / "run.ootrace";
    auto request = arithmetic_request(&registry, temp.path / "cache", snapshot_path);
    request.trace_config = trace::TraceSessionConfig{};
    request.trace_config->output_path = trace_path;

    Runner runner;
    auto result = runner.run(request);

    REQUIRE(result.ok());
    REQUIRE(result.trace_status.ok());
    REQUIRE(result.trace_summary.has_value());
    REQUIRE(result.trace_summary->output_path == trace_path);
    REQUIRE(result.trace_summary->critical_event_count >= 6);
    REQUIRE(result.trace_summary->dropped_telemetry_events == 0);

    auto artifact = trace::read_trace_artifact(trace_path);
    REQUIRE(artifact.ok());
    REQUIRE(std::any_of(artifact.value().events.begin(), artifact.value().events.end(),
                        [](const auto& event) { return event.name == "run.started"; }));
    REQUIRE(std::any_of(artifact.value().events.begin(), artifact.value().events.end(),
                        [](const auto& event) {
                            return event.channel == trace::TraceChannel::kScheduler &&
                                   event.name == "scheduler.ready_batch";
                        }));
    REQUIRE(std::any_of(artifact.value().events.begin(), artifact.value().events.end(),
                        [](const auto& event) {
                            return event.name == "node.completed" && event.node_id == "adder";
                        }));

    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    REQUIRE(snapshot.ok());
    REQUIRE(snapshot.value().attributes.at("trace.format_version") == "1");
    REQUIRE(snapshot.value().attributes.at("trace.payload_digest") ==
            result.trace_summary->payload_digest);
    REQUIRE(snapshot.value().attributes.at("trace.path") == trace_path.string());
    REQUIRE(snapshot.value().attributes.at("trace.event_count") ==
            std::to_string(result.trace_summary->event_count));
}

TEST_CASE("Runner trace overhead fixture disabled", "[.benchmark][runner][trace]") {
    run_trace_overhead_fixture(false);
}

TEST_CASE("Runner trace overhead fixture standard channels", "[.benchmark][runner][trace]") {
    run_trace_overhead_fixture(true);
}

TEST_CASE("Runner API: enabled trace requires a concrete output path",
          "[unit][runner][trace][defensive]") {
    auto registry = arithmetic_registry();
    auto request = arithmetic_request(&registry);
    request.trace_config = trace::TraceSessionConfig{};

    Runner runner;
    auto result = runner.run(request);

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status == RunnerStatus::kInvalidRequest);
    REQUIRE(has_code(result.diagnostics, "OO-RUNNER-REQUEST-TRACE-001"));
}

TEST_CASE("Runner API: product infrastructure is injected into RunContext",
          "[unit][runner][reliability]") {
    concurrency::ThreadPoolOptions pool_options;
    pool_options.num_workers = 1;
    pool_options.num_io_workers = 1;
    concurrency::ThreadPool pool(pool_options);
    resource::ResourceManager resources;
    concurrency::ThreadPool* observed_pool = nullptr;
    resource::ResourceManager* observed_resources = nullptr;

    runtime::NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("ExampleLiteralPair", [&](const compiler::PlanNode& node,
                                                                 runtime::RunContext& context) {
        observed_pool = context.thread_pool();
        observed_resources = &context.resource_manager();
        context.put_data(node.node_id, "out", "example.arithmetic.sum_request.v1",
                         "example.arithmetic.SumRequest", json_payload({{"lhs", 1}, {"rhs", 1}}));
    }));
    REQUIRE(registry.register_executor(
        "ExampleAdder", [](const compiler::PlanNode& node, runtime::RunContext& context) {
            context.put_data(node.node_id, "out", "example.arithmetic.sum_result.v1",
                             "example.arithmetic.SumResult", json_payload({{"sum", 2}}));
        }));

    auto request = arithmetic_request(&registry);
    request.thread_pool = &pool;
    request.resource_manager = &resources;
    Runner runner;
    const auto result = runner.run(request);

    REQUIRE(result.ok());
    REQUIRE(observed_pool == &pool);
    REQUIRE(observed_resources == &resources);
    pool.shutdown();
}

TEST_CASE("Runner API: request validation rejects cache roots that are files",
          "[unit][runner][m17][defensive]") {
    Runner runner;
    TempRoot temp;
    auto registry = arithmetic_registry();
    const auto cache_file = temp.path / "cache-is-file";
    {
        std::ofstream file(cache_file, std::ios::binary | std::ios::trunc);
        file << "not a directory";
    }
    auto request = arithmetic_request(&registry, cache_file);

    const auto result = runner.run(request);

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.stage == RunnerStage::kRequestValidation);
    REQUIRE(result.status == RunnerStatus::kInvalidRequest);
    REQUIRE(has_code(result.diagnostics, "OO-RUNNER-REQUEST-004"));
}

TEST_CASE("Runner API: compile facade returns ExecutionPlan for minimal payload graph",
          "[unit][runner][m17]") {
    Runner runner;
    auto registry = arithmetic_registry();
    auto request = arithmetic_request(&registry);

    auto result = runner.compile(request);

    REQUIRE(result.ok());
    REQUIRE(result.stage == RunnerStage::kComplete);
    REQUIRE(result.status == RunnerStatus::kSucceeded);
    REQUIRE(result.plan.has_value());
    REQUIRE(result.plan->edges.size() == 1);
    REQUIRE(result.plan->edges[0].connection.resolution ==
            compiler::PlanConnectionResolution::kDirectBinding);
}

TEST_CASE("Runner API: compile failure does not execute Runtime",
          "[unit][runner][m17][defensive]") {
    Runner runner;
    runtime::NodeExecutorRegistry registry;
    bool executed = false;
    REQUIRE(registry.register_executor(
        "NeverRuns", [&](const compiler::PlanNode&, runtime::RunContext&) { executed = true; }));

    RunnerRequest request;
    request.graph = arithmetic_graph();
    request.graph.edges[0].to_node_id = "missing_node";
    request.compile_options = runner_compile_options();
    request.run_id = "run-compile-failure";
    request.workflow_name = "compile-failure";
    request.node_executors = &registry;

    auto result = runner.run(request);

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.stage == RunnerStage::kCompile);
    REQUIRE(result.status == RunnerStatus::kCompileFailed);
    REQUIRE_FALSE(executed);
}

TEST_CASE("Runner API: plan validation failure stops before Runtime",
          "[unit][runner][core][defensive]") {
    Runner runner;
    bool executed = false;
    runtime::NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor(
        "ExampleLiteralPair",
        [&](const compiler::PlanNode&, runtime::RunContext&) { executed = true; }));
    REQUIRE(registry.register_executor(
        "ExampleAdder", [&](const compiler::PlanNode&, runtime::RunContext&) { executed = true; }));

    auto request = arithmetic_request(&registry);
    request.run_id = "run-plan-validation";
    request.graph.nodes[0].plugin_id.clear();

    const auto result = runner.run(request);

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.stage == RunnerStage::kCompile);
    REQUIRE(result.status == RunnerStatus::kCompileFailed);
    REQUIRE(has_code(result.diagnostics, "OO-PLAN-VALIDATION-015"));
    REQUIRE_FALSE(executed);
}

TEST_CASE("Runner API: run executes arithmetic payload graph end-to-end", "[unit][runner][m17]") {
    Runner runner;
    std::int64_t observed_sum = 0;
    auto registry = arithmetic_registry(&observed_sum);
    auto request = arithmetic_request(&registry);

    auto result = runner.run(request);

    REQUIRE(result.ok());
    REQUIRE(result.stage == RunnerStage::kComplete);
    REQUIRE(result.status == RunnerStatus::kSucceeded);
    REQUIRE(result.execution.all_succeeded);
    REQUIRE(observed_sum == 2);
    CHECK(result.stage_timings_us.contains("request_admission"));
    CHECK(result.stage_timings_us.contains("compile"));
    CHECK(result.stage_timings_us.contains("plugin_and_framework_execution"));
    CHECK(result.stage_timings_us.contains("trace_finalize"));
    CHECK(result.stage_timings_us.contains("snapshot_validate"));
}

TEST_CASE("Runner API: runtime executor failure is returned as runtime failure",
          "[unit][runner][m17][defensive]") {
    Runner runner;
    runtime::NodeExecutorRegistry empty_registry;
    auto request = arithmetic_request(&empty_registry);

    auto result = runner.run(request);

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.stage == RunnerStage::kRuntime);
    REQUIRE(result.status == RunnerStatus::kRuntimeFailed);
    REQUIRE_FALSE(result.execution.all_succeeded);
    REQUIRE(has_code(result.diagnostics, "OO-RUNTIME-EXECUTOR-001"));
}

TEST_CASE("Runner API: snapshot write failure is separated from runtime success",
          "[unit][runner][m17][provenance][defensive]") {
    Runner runner;
    TempRoot temp;
    std::int64_t observed_sum = 0;
    auto registry = arithmetic_registry(&observed_sum);
    auto request =
        arithmetic_request(&registry, {}, temp.path / "missing-parent" / "snapshot.json");

    auto result = runner.run(request);

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.stage == RunnerStage::kSnapshot);
    REQUIRE(result.status == RunnerStatus::kSnapshotFailed);
    REQUIRE(result.execution.all_succeeded);
    REQUIRE(result.snapshot_status.is_error());
    REQUIRE(observed_sum == 2);
}

TEST_CASE("Runner API: cache root participates in repeated product runs",
          "[unit][runner][m17][cache]") {
    Runner runner;
    TempRoot temp;
    auto registry = arithmetic_registry();
    auto request = arithmetic_request(&registry, temp.path / "cache");

    const auto first = runner.run(request);
    const auto second = runner.run(request);

    REQUIRE(first.ok());
    REQUIRE(second.ok());
    REQUIRE(first.execution.all_succeeded);
    REQUIRE(second.execution.all_succeeded);
    REQUIRE(second.execution.skipped_by_cache > 0);
}

TEST_CASE("Runner API: BlueprintDocument facts enter Snapshot and guard resume",
          "[unit][runner][blueprint_document][cache][provenance][defensive]") {
    Runner runner;
    TempRoot temp;
    const auto cache_root = temp.path / "cache";
    const auto paused_snapshot = temp.path / "document_paused.json";

    int literal_calls = 0;
    runtime::NodeExecutorRegistry paused_registry;
    REQUIRE(paused_registry.register_executor(
        "ExampleLiteralPair", [&](const compiler::PlanNode& node, runtime::RunContext& ctx) {
            ++literal_calls;
            ctx.put_data(node.node_id, "out", "example.arithmetic.sum_request.v1",
                         "example.arithmetic.SumRequest", json_payload({{"lhs", 1}, {"rhs", 1}}));
            ctx.request_pause("document checkpoint");
        }));
    REQUIRE(paused_registry.register_executor(
        "ExampleAdder", [](const compiler::PlanNode&, runtime::RunContext&) {
            throw std::runtime_error("adder must not run before pause");
        }));

    auto request = arithmetic_request(&paused_registry, cache_root, paused_snapshot);
    auto document = blueprint::BlueprintDocument::from_graph(std::move(request.graph)).value();
    document.node_payloads["literal_pair"] = nlohmann::json{{"lhs", 1}, {"rhs", 1}};
    REQUIRE(document.refresh_content_digest().ok());
    request.graph = {};
    request.blueprint_document = document;
    request.run_id = "run-document-paused";

    const auto paused = runner.run(request);
    REQUIRE_FALSE(paused.ok());
    REQUIRE(paused.execution.paused == 1);
    REQUIRE(literal_calls == 1);
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(paused_snapshot);
    REQUIRE(snapshot.ok());
    REQUIRE(snapshot.value().attributes.at("blueprint.format_version") == "2");
    REQUIRE(snapshot.value().attributes.at("blueprint.content_digest") == document.content_digest);
    REQUIRE(snapshot.value().attributes.at("blueprint.execution_digest") ==
            document.compute_execution_digest().value());
    const auto literal =
        std::find_if(snapshot.value().nodes.begin(), snapshot.value().nodes.end(),
                     [](const auto& node) { return node.node_id == "literal_pair"; });
    REQUIRE(literal != snapshot.value().nodes.end());
    REQUIRE_FALSE(literal->attributes.at("configuration_digest").empty());

    auto changed = document;
    changed.node_payloads["literal_pair"] = nlohmann::json{{"lhs", 9}, {"rhs", 1}};
    REQUIRE(changed.refresh_content_digest().ok());
    auto resume =
        arithmetic_request(&paused_registry, cache_root, temp.path / "document_resumed.json");
    resume.graph = {};
    resume.blueprint_document = std::move(changed);
    resume.run_id = "run-document-resume-mismatch";
    resume.resume_snapshot_path = paused_snapshot;

    const auto mismatch = runner.resume(resume);
    REQUIRE_FALSE(mismatch.ok());
    REQUIRE(has_code(mismatch.diagnostics, "OO-RUNNER-RESUME-007"));

    auto ambiguous = arithmetic_request(&paused_registry);
    ambiguous.blueprint_document = document;
    const auto rejected = runner.run(ambiguous);
    REQUIRE_FALSE(rejected.ok());
    REQUIRE(has_code(rejected.diagnostics, "OO-RUNNER-REQUEST-005"));
}

TEST_CASE("Runner selects hybrid simulation and records scheduler facts", "[runner][simulation]") {
    TempRoot temp;
    blueprint::Graph graph;
    graph.id = "runner-simulation-graph";
    auto node = graph_node("event-node", "ExampleEventNode");
    auto trigger = graph_pin("trigger", blueprint::PinDirection::kInput, {}, {});
    trigger.kind = blueprint::PinKind::kEvent;
    node.inputs.push_back(std::move(trigger));
    node.execution.mode = simulation::NodeExecutionMode::kEventDriven;
    node.execution.time_domain_id = "events";
    REQUIRE(graph.add_node(std::move(node)));

    blueprint::BlueprintDocument document;
    document.graph = std::move(graph);
    document.simulation.enabled = true;
    document.simulation.time_domains.push_back(simulation::TimeDomainSpec{
        .id = "events", .mode = simulation::TimeDomainMode::kDiscreteEvent});
    REQUIRE(document.refresh_content_digest().ok());

    runtime::NodeExecutorRegistry registry;
    std::size_t activations = 0;
    REQUIRE(registry.register_executor(
        "ExampleEventNode",
        [&](const compiler::PlanNode&, runtime::RunContext&) { ++activations; }));
    simulation::SimulationRunOptions simulation_options;
    simulation::SimulationEvent event;
    event.event_id = "start";
    event.target_node_id = "event-node";
    event.target_pin_id = "trigger";
    event.time = simulation::SimTime::from_nanoseconds(25).value();
    simulation_options.initial_events.push_back(std::move(event));

    RunnerRequest request;
    request.blueprint_document = std::move(document);
    request.compile_options = runner_compile_options();
    request.run_id = "simulation-run";
    request.workflow_name = "simulation-workflow";
    request.snapshot_path = temp.path / "simulation.snapshot.json";
    request.node_executors = &registry;
    request.simulation_options = std::move(simulation_options);

    Runner runner;
    const auto result = runner.run(request);
    REQUIRE(result.ok());
    REQUIRE(result.simulation_status.has_value());
    CHECK(result.simulation_status->processed_events == 1);
    CHECK(activations == 1);
    provenance::ProvenanceWriter writer;
    const auto snapshot = writer.read_json(request.snapshot_path);
    REQUIRE(snapshot.ok());
    CHECK(snapshot.value().attributes.at("simulation.enabled") == "true");
    CHECK(snapshot.value().attributes.at("simulation.current_time_ns") == "25");
}

TEST_CASE("Runner API: resume restores completed nodes from paused snapshot and cache",
          "[unit][runner][lifecycle][cache]") {
    Runner runner;
    TempRoot temp;
    const auto cache_root = temp.path / "cache";
    const auto paused_snapshot = temp.path / "paused_snapshot.json";
    const auto resumed_snapshot = temp.path / "resumed_snapshot.json";

    int paused_literal_calls = 0;
    runtime::NodeExecutorRegistry paused_registry;
    REQUIRE(paused_registry.register_executor(
        "ExampleLiteralPair", [&](const compiler::PlanNode& node, runtime::RunContext& ctx) {
            ++paused_literal_calls;
            ctx.put_data(node.node_id, "out", "example.arithmetic.sum_request.v1",
                         "example.arithmetic.SumRequest", json_payload({{"lhs", 1}, {"rhs", 1}}));
            ctx.request_pause("operator checkpoint");
        }));
    REQUIRE(paused_registry.register_executor(
        "ExampleAdder", [](const compiler::PlanNode&, runtime::RunContext&) {
            throw std::runtime_error("adder should not run before pause");
        }));

    auto pause_request = arithmetic_request(&paused_registry, cache_root, paused_snapshot);
    pause_request.run_id = "run-paused-arithmetic";
    const auto pause_result = runner.run(pause_request);

    REQUIRE_FALSE(pause_result.ok());
    REQUIRE(pause_result.status == RunnerStatus::kRuntimeFailed);
    REQUIRE(pause_result.execution.succeeded == 1);
    REQUIRE(pause_result.execution.paused == 1);
    REQUIRE(paused_literal_calls == 1);
    REQUIRE(std::filesystem::exists(paused_snapshot));

    int resumed_literal_calls = 0;
    std::int64_t observed_sum = 0;
    runtime::NodeExecutorRegistry resumed_registry;
    REQUIRE(resumed_registry.register_executor(
        "ExampleLiteralPair", [&](const compiler::PlanNode&, runtime::RunContext&) {
            ++resumed_literal_calls;
            throw std::runtime_error("completed literal must be restored from checkpoint cache");
        }));
    REQUIRE(resumed_registry.register_executor("ExampleAdder", [&](const compiler::PlanNode& node,
                                                                   runtime::RunContext& ctx) {
        const auto payload = ctx.get_data(node.node_id, "in", "example.arithmetic.sum_request.v1",
                                          "example.arithmetic.SumRequest");
        const auto request = nlohmann::json::parse(payload_text(payload));
        observed_sum =
            request.at("lhs").get<std::int64_t>() + request.at("rhs").get<std::int64_t>();
        ctx.put_data(node.node_id, "out", "example.arithmetic.sum_result.v1",
                     "example.arithmetic.SumResult", json_payload({{"sum", observed_sum}}));
    }));

    auto resume_request = arithmetic_request(&resumed_registry, cache_root, resumed_snapshot);
    resume_request.run_id = "run-resumed-arithmetic";
    resume_request.resume_snapshot_path = paused_snapshot;
    const auto resume_result = runner.resume(resume_request);

    REQUIRE(resume_result.ok());
    REQUIRE(resume_result.execution.all_succeeded);
    REQUIRE(resume_result.execution.skipped_by_resume == 1);
    REQUIRE(resume_result.execution.succeeded == 1);
    REQUIRE(resumed_literal_calls == 0);
    REQUIRE(observed_sum == 2);

    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(resumed_snapshot);
    REQUIRE(read.ok());
    const auto snapshot = std::move(read).value();
    REQUIRE(snapshot.attributes.at("resume.enabled") == "true");
    REQUIRE(snapshot.attributes.at("resume.source_run_id") == "run-paused-arithmetic");
    REQUIRE(snapshot.attributes.at("resume.skipped_count") == "1");
    const auto* literal = find_snapshot_node(snapshot, "literal_pair");
    REQUIRE(literal != nullptr);
    REQUIRE(literal->skipped_by_resume);
    REQUIRE_FALSE(literal->skipped_by_cache);
}

TEST_CASE("Runner API: resume rejects non-paused snapshots defensively",
          "[unit][runner][lifecycle][defensive]") {
    Runner runner;
    TempRoot temp;
    auto registry = arithmetic_registry();
    auto request = arithmetic_request(&registry, temp.path / "cache", temp.path / "succeeded.json");
    request.run_id = "run-succeeded-snapshot";
    const auto completed = runner.run(request);
    REQUIRE(completed.ok());

    auto resume_request =
        arithmetic_request(&registry, temp.path / "cache", temp.path / "bad_resume.json");
    resume_request.run_id = "run-bad-resume";
    resume_request.resume_snapshot_path = request.snapshot_path;

    const auto resume = runner.resume(resume_request);

    REQUIRE_FALSE(resume.ok());
    REQUIRE(resume.stage == RunnerStage::kRequestValidation);
    REQUIRE(resume.status == RunnerStatus::kInvalidRequest);
    REQUIRE(has_code(resume.diagnostics, "OO-RUNNER-RESUME-002"));
}

TEST_CASE("Runner API: resume requires a readable paused snapshot path",
          "[unit][runner][lifecycle][defensive]") {
    Runner runner;
    auto registry = arithmetic_registry();

    auto missing_path = arithmetic_request(&registry);
    missing_path.run_id = "run-resume-missing-path";
    auto missing_path_result = runner.resume(missing_path);
    REQUIRE_FALSE(missing_path_result.ok());
    REQUIRE(missing_path_result.stage == RunnerStage::kRequestValidation);
    REQUIRE(has_code(missing_path_result.diagnostics, "OO-RUNNER-RESUME-000"));

    TempRoot temp;
    auto unreadable =
        arithmetic_request(&registry, temp.path / "cache", temp.path / "resume-out.json");
    unreadable.run_id = "run-resume-unreadable";
    unreadable.resume_snapshot_path = temp.path / "missing-snapshot.json";
    auto unreadable_result = runner.resume(unreadable);
    REQUIRE_FALSE(unreadable_result.ok());
    REQUIRE(unreadable_result.stage == RunnerStage::kRequestValidation);
    REQUIRE(has_code(unreadable_result.diagnostics, "OO-RUNNER-RESUME-001"));
}

TEST_CASE("Runner API: resume rejects stale or non-resumable checkpoint facts",
          "[unit][runner][lifecycle][defensive]") {
    Runner runner;
    TempRoot temp;
    auto registry = arithmetic_registry();

    auto run_resume = [&](const std::filesystem::path& snapshot_path, std::string run_id) {
        auto request =
            arithmetic_request(&registry, temp.path / "cache", temp.path / (run_id + ".json"));
        request.run_id = std::move(run_id);
        request.resume_snapshot_path = snapshot_path;
        return runner.resume(request);
    };

    const auto graph_mismatch_path = temp.path / "graph_mismatch.json";
    write_paused_snapshot(graph_mismatch_path, "other_graph");
    auto graph_mismatch = run_resume(graph_mismatch_path, "resume-graph-mismatch");
    REQUIRE_FALSE(graph_mismatch.ok());
    REQUIRE(has_code(graph_mismatch.diagnostics, "OO-RUNNER-RESUME-003"));

    const auto plan_mismatch_path = temp.path / "plan_mismatch.json";
    write_paused_snapshot(plan_mismatch_path, "runner_arithmetic_graph", "other_plan");
    auto plan_mismatch = run_resume(plan_mismatch_path, "resume-plan-mismatch");
    REQUIRE_FALSE(plan_mismatch.ok());
    REQUIRE(has_code(plan_mismatch.diagnostics, "OO-RUNNER-RESUME-004"));

    const auto not_resumable_path = temp.path / "not_resumable.json";
    write_paused_snapshot(not_resumable_path, "runner_arithmetic_graph", {}, "literal_pair", true,
                          {{"checkpoint.resumable", "false"}});
    auto not_resumable = run_resume(not_resumable_path, "resume-not-resumable");
    REQUIRE_FALSE(not_resumable.ok());
    REQUIRE(has_code(not_resumable.diagnostics, "OO-RUNNER-RESUME-002"));

    const auto ghost_node_path = temp.path / "ghost_node.json";
    write_paused_snapshot(ghost_node_path, "runner_arithmetic_graph", {}, "ghost_node");
    auto ghost_node = run_resume(ghost_node_path, "resume-ghost-node");
    REQUIRE_FALSE(ghost_node.ok());
    REQUIRE(has_code(ghost_node.diagnostics, "OO-RUNNER-RESUME-005"));

    const auto no_completed_path = temp.path / "no_completed.json";
    write_paused_snapshot(no_completed_path, "runner_arithmetic_graph", {}, "literal_pair", false);
    auto no_completed = run_resume(no_completed_path, "resume-no-completed");
    REQUIRE_FALSE(no_completed.ok());
    REQUIRE(has_code(no_completed.diagnostics, "OO-RUNNER-RESUME-006"));
}

TEST_CASE("Runner API: M16 edge mapping runs through product facade", "[unit][runner][m17][m16]") {
    Runner runner;
    double selected_channel = 0.0;
    auto registry = mapping_registry(&selected_channel);

    RunnerRequest request;
    request.graph = mapping_graph();
    request.compile_options = runner_compile_options({
        mapping_source_schema(),
        mapping_consumer_schema(),
    });
    request.run_id = "run-runner-m16-mapping";
    request.workflow_name = "runner-m16-mapping";
    request.node_executors = &registry;

    auto result = runner.run(request);

    REQUIRE(result.ok());
    REQUIRE(result.plan.has_value());
    REQUIRE(result.plan->edges[0].connection.resolution ==
            compiler::PlanConnectionResolution::kDeclarativeMapping);
    REQUIRE(result.execution.all_succeeded);
    REQUIRE(selected_channel == 41.0);
}

TEST_CASE("Runner API: event sink exceptions do not escape product facade",
          "[unit][runner][m17][defensive]") {
    Runner runner;
    auto registry = arithmetic_registry();
    auto request = arithmetic_request(&registry);
    request.event_sink = [](const runtime::ExecutionEvent&) {
        throw std::runtime_error("event sink must be isolated");
    };

    auto result = runner.run(request);

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status == RunnerStatus::kTraceFailed);
    REQUIRE(result.trace_status.location() == "runtime.events");
    REQUIRE(result.execution.all_succeeded);
}

TEST_CASE("Runner persists a paused nested DAG continuation without replaying side effects",
          "[unit][runner][language][checkpoint]") {
    TempRoot temp;
    Runner runner;
    compiler::ExecutionPlan plan;
    plan.id = "nested-pause-plan";
    plan.graph_id = "nested-pause-graph";
    plan.version = 3;
    plan.language.root_asset_id = "root";
    plan.language.digest = "nested-pause-program";
    compiler::PlanNode call;
    call.node_id = "call";
    call.plugin_id = "openocean.language";
    call.manifest_node_id = "Builtin.Language";
    call.language.kind = blueprint::LanguageNodeKind::kCall;
    call.language.target_asset_id = "child";
    plan.nodes = {call};
    plan.topological_order = {"call"};
    compiler::CompiledCallable child;
    child.asset_id = "child";
    child.asset_digest = "child-v1";
    child.signature.kind = blueprint::CallableKind::kProcedure;
    child.signature.signature_id = "child-void";
    compiler::PlanNode first;
    first.node_id = "first";
    first.plugin_id = "test.language";
    first.manifest_node_id = "FirstEffect";
    compiler::PlanNode second;
    second.node_id = "second";
    second.plugin_id = "test.language";
    second.manifest_node_id = "SecondEffect";
    child.nodes = {first, second};
    child.topological_order = {"first", "second"};
    plan.language.callables = {child};
    int first_effects = 0;
    int second_effects = 0;
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor("FirstEffect", [&](const auto&, runtime::RunContext& ctx) {
        ++first_effects;
        ctx.request_pause("pause inside child after first effect");
    }));
    REQUIRE(
        executors.register_executor("SecondEffect", [&](const auto&, auto&) { ++second_effects; }));
    RunnerRequest request;
    request.precompiled_plan = plan;
    request.run_id = "nested-original";
    request.workflow_name = "Nested checkpoint";
    request.snapshot_path = temp.path / "paused.json";
    request.cache_root = temp.path / "cache";
    request.node_executors = &executors;
    const auto paused = runner.run(request);
    for (const auto& diagnostic : paused.diagnostics) UNSCOPED_INFO(diagnostic.message);
    REQUIRE(paused.execution.paused == 1);
    REQUIRE(paused.execution.succeeded == 0);
    REQUIRE(paused.execution.failed == 0);
    REQUIRE(first_effects == 1);
    REQUIRE(second_effects == 0);
    provenance::ProvenanceWriter writer;
    const auto saved = writer.read_json(request.snapshot_path);
    REQUIRE(saved.ok());
    REQUIRE(saved.value().attributes.contains("checkpoint.language.json"));
    request.run_id = "nested-resumed";
    request.resume_snapshot_path = request.snapshot_path;
    request.snapshot_path = temp.path / "resumed.json";
    const auto resumed = runner.resume(request);
    for (const auto& diagnostic : resumed.diagnostics) UNSCOPED_INFO(diagnostic.message);
    REQUIRE(resumed.ok());
    REQUIRE(resumed.execution.succeeded == 1);
    REQUIRE(first_effects == 1);
    REQUIRE(second_effects == 1);
    const auto resumed_snapshot = writer.read_json(request.snapshot_path);
    REQUIRE(resumed_snapshot.ok());
    const auto previous_effect =
        std::find_if(resumed_snapshot.value().nodes.begin(), resumed_snapshot.value().nodes.end(),
                     [](const auto& node) { return node.manifest_node_id == "FirstEffect"; });
    REQUIRE(previous_effect != resumed_snapshot.value().nodes.end());
    REQUIRE(previous_effect->completed);
    REQUIRE(previous_effect->attributes.at("language.source_node_id") == "first");
    REQUIRE(previous_effect->attributes.at("resume.source_run_id") == "nested-original");

    SECTION("altered nested call binding is rejected before any activation") {
        auto altered = saved.value();
        auto calls = nlohmann::json::parse(altered.attributes.at("checkpoint.language.json"));
        calls["unrelated"] = calls.at("call");
        calls.erase("call");
        altered.attributes["checkpoint.language.json"] = calls.dump();
        REQUIRE(writer.write_json(altered, temp.path / "altered.json").ok());
        request.run_id = "invalid-call-binding";
        request.resume_snapshot_path = temp.path / "altered.json";
        const auto rejected = runner.resume(request);
        REQUIRE_FALSE(rejected.ok());
        REQUIRE(has_code(rejected.diagnostics, "OO-RUNNER-RESUME-LANGUAGE-001"));
        REQUIRE(first_effects == 1);
        REQUIRE(second_effects == 1);
    }
    SECTION("changed frozen program identity is rejected") {
        request.run_id = "changed-program";
        request.precompiled_plan->language.callables[0].asset_digest = "child-v2";
        const auto rejected = runner.resume(request);
        REQUIRE_FALSE(rejected.ok());
        REQUIRE(first_effects == 1);
        REQUIRE(second_effects == 1);
    }
    SECTION("forged internal source is rejected without replay") {
        auto altered = saved.value();
        const auto source =
            std::find_if(altered.nodes.begin(), altered.nodes.end(),
                         [](const auto& node) { return node.manifest_node_id == "FirstEffect"; });
        REQUIRE(source != altered.nodes.end());
        source->attributes["language.asset_digest"] = "forged-source";
        REQUIRE(writer.write_json(altered, temp.path / "forged-source.json").ok());
        request.resume_snapshot_path = temp.path / "forged-source.json";
        const auto rejected = runner.resume(request);
        REQUIRE_FALSE(rejected.ok());
        REQUIRE(has_code(rejected.diagnostics, "OO-RUNNER-RESUME-005"));
        REQUIRE(first_effects == 1);
        REQUIRE(second_effects == 1);
    }
    SECTION("oversized internal observation is rejected without replay") {
        auto altered = saved.value();
        const auto source =
            std::find_if(altered.nodes.begin(), altered.nodes.end(),
                         [](const auto& node) { return node.manifest_node_id == "FirstEffect"; });
        REQUIRE(source != altered.nodes.end());
        source->attributes["large"] = std::string(16U * 1024U * 1024U, 'x');
        REQUIRE(writer.write_json(altered, temp.path / "oversized-source.json").ok());
        request.resume_snapshot_path = temp.path / "oversized-source.json";
        const auto rejected = runner.resume(request);
        REQUIRE_FALSE(rejected.ok());
        REQUIRE(has_code(rejected.diagnostics, "OO-RUNNER-RESUME-PROVENANCE-001"));
        REQUIRE(first_effects == 1);
        REQUIRE(second_effects == 1);
    }
}

TEST_CASE("Runner does not report success when an execution event consumer throws",
          "[unit][runner][defensive]") {
    TempRoot temp;
    auto registry = arithmetic_registry();
    auto request = arithmetic_request(&registry, {}, temp.path / "events.json");
    request.event_sink = [](const runtime::ExecutionEvent&) {
        throw std::runtime_error("event observer failure");
    };
    Runner runner;
    const auto result = runner.run(request);
    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status == RunnerStatus::kTraceFailed);
    REQUIRE(result.trace_status.location() == "runtime.events");
    REQUIRE(has_code(result.diagnostics, "OO-RUNNER-TRACE-001"));
}

TEST_CASE("Runner rejects malformed fixed JSON strings before starting an executor",
          "[unit][runner][defensive]") {
    runtime::NodeExecutorRegistry registry;
    int activations = 0;
    REQUIRE(registry.register_executor("LiteralPair", [&](const auto&, auto&) { ++activations; }));
    auto request = arithmetic_request(&registry);
    Runner runner;
    const auto compiled = runner.compile(request);
    REQUIRE(compiled.ok());
    request.precompiled_plan = compiled.plan;
    auto document = blueprint::BlueprintDocument::from_graph(request.graph);
    REQUIRE(document.ok());
    document.value().node_payloads["literal_pair"] = {
        {"value", std::string(1, static_cast<char>(0xff))}};
    request.graph = {};
    request.blueprint_document = std::move(document).value();
    const auto result = runner.run(request);
    REQUIRE_FALSE(result.ok());
    REQUIRE(has_code(result.diagnostics, "OO-RUNNER-PAYLOAD-001"));
    REQUIRE(activations == 0);
}

namespace {
app::EngineConfig preparation_test_config(const TempRoot& temp) {
    app::EngineConfig config;
    config.workspace_root = temp.path / "workspace";
    config.plugin_store_root = temp.path / "plugins";
    config.thread_pool_workers = 1;
    config.thread_pool_io_workers = 1;
    return config;
}
blueprint::BlueprintDocument preparation_test_document() {
    blueprint::Graph graph;
    graph.id = "prepared.graph";
    auto node = graph_node("constant", "Builtin.Value.Number");
    node.plugin_id = "openocean.builtin";
    node.plugin_version = "0.7.0";
    node.abi_version = "m07";
    node.outputs.push_back(
        graph_pin("value", blueprint::PinDirection::kOutput, "BuiltinValue", "builtin.value"));
    graph.nodes.push_back(std::move(node));
    auto document = blueprint::BlueprintDocument::from_graph(std::move(graph));
    REQUIRE(document.ok());
    document.value().node_payloads["constant"] = nlohmann::json{{"value", 7}};
    REQUIRE(document.value().refresh_content_digest().ok());
    return std::move(document).value();
}
app::engine::RunPreparationInput preparation_test_input(app::engine::RunResources& infrastructure,
                                                        blueprint::BlueprintDocument document) {
    app::engine::RunPreparationInput input;
    input.document = std::move(document);
    input.resources = std::make_shared<app::engine::RunResourceBundle>(
        infrastructure.config, infrastructure.engine_threads, infrastructure.artifact_budget,
        infrastructure.worker_budget);
    input.control = std::make_shared<runtime::RunControl>();
    return input;
}
}  // namespace

TEST_CASE("Prepared runs own frozen plans and executor lifetimes after preparation returns",
          "[unit][runner][prepared-run]") {
    TempRoot temp;
    app::engine::RunResources infrastructure(preparation_test_config(temp));
    app::engine::RunPreparation preparation(infrastructure.config, infrastructure.worker_budget);
    auto document = preparation_test_document();
    auto input = preparation_test_input(infrastructure, document);
    std::weak_ptr<app::engine::RunResourceBundle> lifetime = input.resources;
    app::RunOptions options;
    options.run_id = "prepared.run";
    auto prepared = app::engine::PreparedRunFactory::prepare(infrastructure.config, preparation,
                                                             std::move(input), options, {});
    REQUIRE(std::holds_alternative<std::unique_ptr<app::engine::PreparedRun>>(prepared));
    auto& executable = std::get<std::unique_ptr<app::engine::PreparedRun>>(prepared);
    static_assert(!std::is_move_constructible_v<app::engine::PreparedRun>);
    static_assert(std::is_same_v<decltype(executable->plan()), const compiler::ExecutionPlan&>);
    const auto frozen = executable->plan().to_json();
    document.graph.id = "edited.after.prepare";
    document.graph.nodes.clear();
    CHECK(executable->plan().graph_id == "prepared.graph");
    CHECK_FALSE(lifetime.expired());
    CHECK(infrastructure.worker_budget->stats().peak_workers == 0);
    const auto executed = executable->execute();
    REQUIRE(executed.ok());
    CHECK(executed.stage_timings_us.contains("prepare.request_admission"));
    CHECK(executed.stage_timings_us.contains("prepare.worker_startup"));
    CHECK(executed.stage_timings_us.contains("prepare.compile_and_plan_freeze"));
    CHECK(executed.stage_timings_us.contains("runner_total"));
    CHECK_FALSE(executed.compile_cache_hit);
    REQUIRE(executed.plan.has_value());
    CHECK(executed.plan->to_json() == frozen);
    CHECK(executable->plan().to_json() == frozen);
    executable.reset();
    CHECK(lifetime.expired());
    CHECK(infrastructure.worker_budget->stats().active_workers == 0);
}

TEST_CASE("Prepared runs refuse compile failures and preserve request validation precedence",
          "[unit][runner][prepared-run]") {
    TempRoot temp;
    app::engine::RunResources infrastructure(preparation_test_config(temp));
    app::engine::RunPreparation preparation(infrastructure.config, infrastructure.worker_budget);
    auto document = preparation_test_document();
    document.graph.nodes.front().outputs.front().type_id = "unregistered.preparation.type";
    app::RunOptions options;
    options.run_id = "refused.run";
    options.snapshot_path = temp.path / "must-not-exist.json";
    bool invalid_request = false;
    SECTION("compile failure yields no execution object") {}
    SECTION("invalid cache path is reported before graph compilation") {
        invalid_request = true;
        options.cache_root = temp.path / "cache-file";
        std::ofstream(options.cache_root) << "not a directory";
    }
    auto prepared = app::engine::PreparedRunFactory::prepare(
        infrastructure.config, preparation,
        preparation_test_input(infrastructure, std::move(document)), options, {});
    REQUIRE(std::holds_alternative<RunnerResult>(prepared));
    const auto& refused = std::get<RunnerResult>(prepared);
    CHECK_FALSE(refused.ok());
    CHECK(refused.status ==
          (invalid_request ? RunnerStatus::kInvalidRequest : RunnerStatus::kCompileFailed));
    if (invalid_request) CHECK(has_code(refused.diagnostics, "OO-RUNNER-REQUEST-004"));
    CHECK(infrastructure.worker_budget->stats().peak_workers == 0);
    CHECK_FALSE(std::filesystem::exists(options.snapshot_path));
}
