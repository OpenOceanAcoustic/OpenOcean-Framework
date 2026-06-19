#include "openocean/cache/cache_store.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/command/command_runtime.hpp"
#include "openocean/compiler/execution_plan.hpp"
#include "openocean/compiler/graph_compiler.hpp"
#include "openocean/plugin/manifest.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifndef OO_COMMAND_MOCK_TOOL_PATH
#error "OO_COMMAND_MOCK_TOOL_PATH must be defined by CMake"
#endif

using namespace openocean;

namespace {

struct TempDir {
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root = std::filesystem::temp_directory_path() /
               ("openocean_command_runtime_" + std::to_string(stamp));
        std::filesystem::create_directories(root);
    }

    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    std::filesystem::path root;
};

command::DataPayload bytes(std::string_view text) {
    return command::DataPayload(text.begin(), text.end());
}

std::string text(const command::DataPayload& payload) {
    return std::string(payload.begin(), payload.end());
}

std::filesystem::path mock_tool_path() {
    return std::filesystem::path(OO_COMMAND_MOCK_TOOL_PATH);
}

command::CommandSpec success_spec(const std::filesystem::path& staging_root) {
    command::CommandSpec spec;
    spec.executable = mock_tool_path();
    spec.arguments = {"success", "{input}", "{output}"};
    spec.staging_root = staging_root;
    spec.output_pin_id = std::string(command::kCommandOutputPinId);
    spec.cache_identity = "mock-command-success-v1";
    spec.timeout = std::chrono::milliseconds(5000);
    return spec;
}

compiler::PlanPinContract output_pin(std::string pin_id = "output") {
    compiler::PlanPinContract pin;
    pin.pin_id = std::move(pin_id);
    pin.schema_id = std::string(command::kCommandJsonSchemaId);
    pin.type_id = std::string(command::kCommandJsonTypeId);
    pin.contract_version = 1;
    return pin;
}

compiler::ExecutionPlan command_plan() {
    compiler::PlanNode node;
    node.node_id = "external_command";
    node.manifest_node_id = std::string(command::kCommandExternalNodeId);
    node.plugin_id = std::string(command::kCommandPluginId);
    node.contract_version = 1;
    node.adapter_id = "mock-command-success-v1";
    node.outputs.push_back(output_pin());

    compiler::ExecutionPlan plan;
    plan.id = "command_plan";
    plan.graph_id = "command_graph";
    plan.version = 1;
    plan.nodes.push_back(node);
    plan.topological_order.push_back(node.node_id);
    return plan;
}

std::string diagnostics_text(const std::vector<diagnostics::Diagnostic>& diagnostics) {
    std::ostringstream out;
    for (const auto& diagnostic : diagnostics) {
        out << diagnostic.code << ':' << diagnostic.message << ';';
    }
    return out.str();
}

bool has_diagnostic_code(const std::vector<diagnostics::Diagnostic>& diagnostics,
                         std::string_view code) {
    return std::any_of(diagnostics.begin(), diagnostics.end(), [&](const auto& diagnostic) {
        return diagnostic.code == code;
    });
}

template <typename Range>
bool contains_text(const Range& values, std::string_view expected) {
    return std::any_of(values.begin(), values.end(), [&](const auto& value) {
        return value == expected;
    });
}

blueprint::Pin graph_input_pin() {
    blueprint::Pin pin;
    pin.id = std::string(command::kCommandInputPinId);
    pin.display_name = "Input";
    pin.direction = blueprint::PinDirection::kInput;
    pin.kind = blueprint::PinKind::kData;
    pin.schema_id = std::string(command::kCommandJsonSchemaId);
    pin.type_id = std::string(command::kCommandJsonTypeId);
    pin.contract_version = 1;
    return pin;
}

blueprint::Pin graph_output_pin() {
    blueprint::Pin pin;
    pin.id = std::string(command::kCommandOutputPinId);
    pin.display_name = "Output";
    pin.direction = blueprint::PinDirection::kOutput;
    pin.kind = blueprint::PinKind::kData;
    pin.schema_id = std::string(command::kCommandJsonSchemaId);
    pin.type_id = std::string(command::kCommandJsonTypeId);
    pin.contract_version = 1;
    return pin;
}

blueprint::Node graph_command_node(std::string id, std::string adapter_id) {
    blueprint::Node node;
    node.id = std::move(id);
    node.manifest_node_id = std::string(command::kCommandExternalNodeId);
    node.display_name = "External Command";
    node.plugin_id = std::string(command::kCommandPluginId);
    node.contract_version = 1;
    node.adapter_id = std::move(adapter_id);
    node.input_mode = "memory";
    node.streaming_mode = "none";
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

blueprint::Graph command_blueprint_graph() {
    blueprint::Graph graph;
    graph.id = "command_blueprint_e2e";

    auto source = graph_command_node("source_command", "mock-command-success-v1");
    source.outputs.push_back(graph_output_pin());

    auto sink = graph_command_node("sink_command", "mock-command-success-v1");
    sink.inputs.push_back(graph_input_pin());
    sink.outputs.push_back(graph_output_pin());

    graph.nodes = {source, sink};
    graph.edges = {graph_edge("e_source_sink",
                              "source_command",
                              std::string(command::kCommandOutputPinId),
                              "sink_command",
                              std::string(command::kCommandInputPinId))};
    return graph;
}

}  // namespace

TEST_CASE("CommandRuntime contracts expose manifest schemas and pin types", "[command][unit][contract]") {
    plugin::PluginManifestValidator validator;
    const auto manifest = command::command_plugin_manifest();
    const auto validation = validator.validate(manifest);
    INFO(diagnostics_text(validation.diagnostics));
    REQUIRE(validation.ok());
    REQUIRE(manifest.plugin_id == command::kCommandPluginId);
    REQUIRE(manifest.version == "0.8.0");
    REQUIRE(plugin::PluginManifest::from_json(manifest.to_json()) == manifest);

    const auto* node = manifest.find_node(command::kCommandExternalNodeId);
    REQUIRE(node != nullptr);
    REQUIRE(node->domain_role == core::DomainRole::kControl);
    REQUIRE(contains_text(node->parameter_schemas, command::kCommandSpecSchemaId));
    REQUIRE(contains_text(node->input_schemas, command::kCommandJsonSchemaId));
    REQUIRE(contains_text(node->output_schemas, command::kCommandJsonSchemaId));
    REQUIRE(std::any_of(node->input_modes.begin(), node->input_modes.end(), [](const auto mode) {
        return mode == plugin::InputMode::kMemory;
    }));

    const auto schemas = command::command_schemas();
    const auto has_schema = [&](std::string_view name) {
        return std::any_of(schemas.begin(), schemas.end(), [&](const schema::Schema& candidate) {
            return candidate.name == name &&
                   schema::Schema::from_json(candidate.to_json()) == candidate;
        });
    };
    REQUIRE(has_schema(command::kCommandJsonSchemaId));
    REQUIRE(has_schema(command::kCommandSpecSchemaId));
    REQUIRE(std::any_of(schemas.begin(), schemas.end(), [](const schema::Schema& candidate) {
        return candidate.name == command::kCommandSpecSchemaId &&
               candidate.find_field("executable") != nullptr &&
               candidate.find_field("cache_identity") != nullptr &&
               candidate.find_field("allow_path_traversal") != nullptr;
    }));

    const auto pin_types = command::command_pin_types();
    REQUIRE(pin_types.size() == 1);
    REQUIRE(pin_types.front().id == command::kCommandJsonTypeId);
    REQUIRE(pin_types.front().schema_id == command::kCommandJsonSchemaId);
    REQUIRE(pin_types.front().role == core::DomainRole::kControl);

    auto registry = command::command_type_registry();
    REQUIRE(registry.find_type(command::kCommandJsonTypeId) != nullptr);
    const auto check = registry.check_connection(command::kCommandJsonTypeId,
                                                 command::kCommandJsonTypeId);
    REQUIRE(check.ok());
}

TEST_CASE("CommandRuntime: runs mock executable through isolated staging", "[command][unit]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    command::CommandRuntime runtime;

    auto result = runtime.run(spec, bytes("{\"range_m\":1200}"));

    REQUIRE(result.ok());
    REQUIRE(result.exit_code == 0);
    REQUIRE(result.stdout_text.find("mock command completed") != std::string::npos);
    REQUIRE_FALSE(result.stderr_truncated);
    REQUIRE_FALSE(std::filesystem::exists(result.staging_directory));

    auto parsed = nlohmann::json::parse(text(result.output_payload));
    REQUIRE(parsed.at("ok").get<bool>());
    REQUIRE(parsed.at("echo").at("range_m").get<int>() == 1200);
}

TEST_CASE("CommandRuntime: preserves stderr without failing successful command", "[command][unit]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments = {"stderr-success", "{input}", "{output}"};

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{\"ok\":true}"));

    REQUIRE(result.ok());
    REQUIRE(result.stderr_text.find("non fatal warning") != std::string::npos);
}

TEST_CASE("CommandRuntime: reports non-zero exit with captured stderr", "[command][unit]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments = {"fail"};

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{}"));

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.code() == ErrorCode::kPluginError);
    REQUIRE(result.exit_code == 7);
    REQUIRE(result.stderr_text.find("mock command failed") != std::string::npos);
    REQUIRE_FALSE(std::filesystem::exists(result.staging_directory));
}

TEST_CASE("CommandRuntime: terminates timed out command", "[command][unit]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments = {"sleep", "2000"};
    spec.timeout = std::chrono::milliseconds(100);

    command::CommandRuntime runtime;
    const auto started = std::chrono::steady_clock::now();
    auto result = runtime.run(spec, bytes("{}"));
    const auto elapsed = std::chrono::steady_clock::now() - started;

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.code() == ErrorCode::kTimeout);
    REQUIRE(result.timed_out);
    REQUIRE(elapsed < std::chrono::seconds(2));
}

TEST_CASE("CommandRuntime: fails when output file is missing", "[command][unit]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments = {"missing-output"};

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{}"));

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.code() == ErrorCode::kFileNotFound);
    REQUIRE(result.status.field_path() == "output_file");
}

TEST_CASE("CommandRuntime: rejects path traversal before launching process", "[command][unit]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.output_file = "../escape.json";

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{}"));

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.code() == ErrorCode::kInvalidArgument);
    REQUIRE(result.status.field_path() == "output_file");
}

TEST_CASE("CommandRuntime: rejects missing executable before staging process output",
          "[command][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.executable = temp.root / "missing-command-tool";

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{}"));

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.code() == ErrorCode::kFileNotFound);
    REQUIRE(result.status.field_path() == "executable");
}

TEST_CASE("CommandRuntime: rejects malformed JSON input before launch", "[command][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{"));

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.code() == ErrorCode::kJsonSyntax);
    REQUIRE(result.status.field_path() == "input");
}

TEST_CASE("CommandRuntime: rejects malformed JSON output from command", "[command][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments = {"malformed-output", "{input}", "{output}"};

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{}"));

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.code() == ErrorCode::kJsonSyntax);
    REQUIRE(result.status.field_path() == "output_file");
}

TEST_CASE("CommandRuntime: truncates oversized process streams without losing output",
          "[command][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments = {"large-streams", "{input}", "{output}"};
    spec.max_stdout_bytes = 32;
    spec.max_stderr_bytes = 33;

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{}"));

    REQUIRE(result.ok());
    REQUIRE(result.stdout_truncated);
    REQUIRE(result.stderr_truncated);
    REQUIRE(result.stdout_text.size() == spec.max_stdout_bytes);
    REQUIRE(result.stderr_text.size() == spec.max_stderr_bytes);
    REQUIRE(nlohmann::json::parse(text(result.output_payload)).at("ok").get<bool>());
}

TEST_CASE("CommandRuntime: keeps staging directory on failure when requested",
          "[command][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments = {"fail"};
    spec.keep_staging_on_failure = true;

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{}"));

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.kept_staging);
    REQUIRE(std::filesystem::exists(result.staging_directory));
    REQUIRE(std::filesystem::exists(result.staging_directory / spec.input_file));
}

TEST_CASE("CommandSpec: round trips through JSON and validates decoded spec", "[command][unit]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments.push_back("--flag");
    spec.keep_staging_on_failure = true;

    const auto encoded = command::command_spec_to_json(spec);
    auto decoded = command::command_spec_from_json(encoded);

    REQUIRE(decoded.ok());
    REQUIRE(decoded.value().executable == spec.executable);
    REQUIRE(decoded.value().arguments == spec.arguments);
    REQUIRE(decoded.value().staging_root == spec.staging_root);
    REQUIRE(decoded.value().keep_staging_on_failure);
}

TEST_CASE("CommandRuntime smoke: compiles and runs connected Blueprint command nodes",
          "[command][unit][blueprint][runtime][smoke]") {
    TempDir temp;
    auto graph = command_blueprint_graph();

    compiler::GraphCompiler compiler(command::command_type_registry());
    auto compiled = compiler.compile(graph);
    INFO(diagnostics_text(compiled.diagnostics));
    REQUIRE(compiled.ok());
    REQUIRE(compiled.plan.has_value());
    REQUIRE(compiled.plan->nodes.size() == 2);
    REQUIRE(compiled.plan->edges.size() == 1);

    command::CommandRuntimeOptions options;
    options.specs_by_node_id["source_command"] = success_spec(temp.root);
    options.specs_by_node_id["sink_command"] = success_spec(temp.root);
    options.default_inputs_by_node_id["source_command"] = bytes("{\"seed\":7}");

    runtime::NodeExecutorRegistry registry;
    REQUIRE(command::install_command_node_executor(registry, options).ok());

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    runtime::RunContext ctx("run-command-blueprint-smoke", graph.id);
    const auto result = executor.execute(*compiled.plan, ctx);

    INFO(diagnostics_text(ctx.diagnostic_sink().collect_all()));
    REQUIRE(result.all_succeeded);
    REQUIRE(ctx.has_data("sink_command",
                         std::string(command::kCommandOutputPinId),
                         std::string(command::kCommandJsonSchemaId),
                         std::string(command::kCommandJsonTypeId)));
    const auto payload = ctx.get_data("sink_command",
                                      std::string(command::kCommandOutputPinId),
                                      std::string(command::kCommandJsonSchemaId),
                                      std::string(command::kCommandJsonTypeId));
    const auto parsed = nlohmann::json::parse(text(payload));
    REQUIRE(parsed.at("echo").at("echo").at("seed").get<int>() == 7);
}

TEST_CASE("CommandRuntime adapter: executes command node from ExecutionPlan", "[command][unit][runtime]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    command::CommandRuntimeOptions options;
    options.specs_by_node_id["external_command"] = spec;
    options.default_inputs_by_node_id["external_command"] = bytes("{\"bearing_deg\":42}");

    runtime::NodeExecutorRegistry registry;
    auto installed = command::install_command_node_executor(registry, options);
    REQUIRE(installed.ok());

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    runtime::RunContext ctx("run-command-adapter", "command-runtime");
    const auto plan = command_plan();
    auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(ctx.has_data("external_command", "output", "CommandJson", "command.json"));
    const auto payload = ctx.get_data("external_command", "output", "CommandJson", "command.json");
    auto parsed = nlohmann::json::parse(text(payload));
    REQUIRE(parsed.at("echo").at("bearing_deg").get<int>() == 42);
}

TEST_CASE("CommandRuntime adapter: emits diagnostic on command failure", "[command][unit][runtime]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments = {"fail"};
    command::CommandRuntimeOptions options;
    options.specs_by_node_id["external_command"] = spec;

    runtime::NodeExecutorRegistry registry;
    auto installed = command::install_command_node_executor(registry, options);
    REQUIRE(installed.ok());

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    runtime::RunContext ctx("run-command-fail", "command-runtime");
    const auto plan = command_plan();
    auto result = executor.execute(plan, ctx);
    const auto diagnostics = ctx.diagnostic_sink().collect_all();

    REQUIRE(result.failed == 1);
    REQUIRE(has_diagnostic_code(diagnostics, "OO-COMMAND-EXIT-001"));
}

TEST_CASE("CommandRuntime adapter: requires command cache identity in ExecutionPlan",
          "[command][unit][runtime][cache]") {
    TempDir temp;
    command::CommandRuntimeOptions options;
    options.specs_by_node_id["external_command"] = success_spec(temp.root);

    runtime::NodeExecutorRegistry registry;
    REQUIRE(command::install_command_node_executor(registry, options).ok());

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    runtime::RunContext ctx("run-command-identity", "command-runtime");
    auto plan = command_plan();
    plan.nodes.front().adapter_id = "different-command-contract";
    auto result = executor.execute(plan, ctx);
    const auto diagnostics = ctx.diagnostic_sink().collect_all();

    REQUIRE(result.failed == 1);
    REQUIRE(has_diagnostic_code(diagnostics, "OO-COMMAND-SPEC-001"));
}

TEST_CASE("CommandRuntime adapter: command output participates in cache and RunSnapshot",
          "[command][unit][runtime][cache][provenance]") {
    TempDir temp;
    cache::FileCacheStore store((temp.root / "cache").string());

    auto plan = command_plan();
    command::CommandRuntimeOptions first_options;
    first_options.specs_by_node_id["external_command"] = success_spec(temp.root);
    first_options.default_inputs_by_node_id["external_command"] = bytes("{\"sample\":1}");

    runtime::NodeExecutorRegistry first_registry;
    REQUIRE(command::install_command_node_executor(first_registry, first_options).ok());
    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&first_registry);
    runtime::RunContext first_ctx("run-command-cache-write", "command-runtime");
    first_ctx.set_cache_store(&store);
    auto first = executor.execute(plan, first_ctx);
    REQUIRE(first.all_succeeded);

    command::CommandRuntimeOptions second_options;
    auto failing_spec = success_spec(temp.root);
    failing_spec.arguments = {"fail"};
    second_options.specs_by_node_id["external_command"] = failing_spec;

    runtime::NodeExecutorRegistry second_registry;
    REQUIRE(command::install_command_node_executor(second_registry, second_options).ok());
    executor.set_node_executor_registry(&second_registry);
    runtime::RunContext second_ctx("run-command-cache-hit", "command-runtime");
    second_ctx.set_cache_store(&store);
    const auto snapshot_path = temp.root / "command_snapshot.json";
    second_ctx.set_run_snapshot_path(snapshot_path);
    auto second = executor.execute(plan, second_ctx);

    REQUIRE(second.all_succeeded);
    REQUIRE(second.skipped_by_cache == 1);
    REQUIRE(second_ctx.has_data("external_command", "output", "CommandJson", "command.json"));
    REQUIRE(second_ctx.last_run_snapshot_status().ok());

    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    auto snapshot = std::move(read).value();
    REQUIRE(std::any_of(snapshot.cache_records.begin(), snapshot.cache_records.end(), [](const auto& record) {
        return record.node_id == "external_command" && record.outcome == "hit";
    }));
    REQUIRE(std::any_of(snapshot.outputs.begin(), snapshot.outputs.end(), [](const auto& output) {
        return output.node_id == "external_command" && output.pin_id == "output" &&
               output.digest.size() == 64;
    }));
}
