#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "openocean/blueprint/graph.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/command/command_runtime.hpp"
#include "openocean/compiler/execution_plan.hpp"
#include "openocean/compiler/graph_compiler.hpp"
#include "openocean/plugin/manifest.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"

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

std::filesystem::path mock_tool_path() { return std::filesystem::path(OO_COMMAND_MOCK_TOOL_PATH); }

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

command::CommandSpec artifact_spec(const std::filesystem::path& staging_root) {
    auto spec = success_spec(staging_root);
    spec.arguments = {"artifact", "{input}", "{output}"};
    spec.output_file = "artifact_output.bin";
    spec.output_as_artifact = true;
    spec.require_json_output = false;
    spec.output_artifact_media_type = "application/vnd.openocean.mock-artifact";
    spec.output_artifact_content_encoding = "binary";
    spec.output_pin_id = std::string(command::kCommandOutputPinId);
    spec.cache_identity = "mock-command-artifact-v1";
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

compiler::PlanPinContract artifact_output_pin(std::string pin_id = "output") {
    compiler::PlanPinContract pin;
    pin.pin_id = std::move(pin_id);
    pin.schema_id = std::string(command::kCommandArtifactSchemaId);
    pin.type_id = std::string(command::kCommandArtifactTypeId);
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

compiler::ExecutionPlan command_artifact_plan() {
    compiler::PlanNode node;
    node.node_id = "external_command_artifact";
    node.manifest_node_id = std::string(command::kCommandExternalNodeId);
    node.plugin_id = std::string(command::kCommandPluginId);
    node.contract_version = 1;
    node.adapter_id = "mock-command-artifact-v1";
    node.outputs.push_back(artifact_output_pin());

    compiler::ExecutionPlan plan;
    plan.id = "command_artifact_plan";
    plan.graph_id = "command_artifact_graph";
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
    return std::any_of(diagnostics.begin(), diagnostics.end(),
                       [&](const auto& diagnostic) { return diagnostic.code == code; });
}

const provenance::NodeExecutionRecord* find_snapshot_node(const provenance::RunSnapshot& snapshot,
                                                          std::string_view node_id) {
    const auto it = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(),
                                 [&](const auto& record) { return record.node_id == node_id; });
    return it == snapshot.nodes.end() ? nullptr : &(*it);
}

template <typename Range>
bool contains_text(const Range& values, std::string_view expected) {
    return std::any_of(values.begin(), values.end(),
                       [&](const auto& value) { return value == expected; });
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

blueprint::Edge graph_edge(std::string id, std::string from_node_id, std::string from_pin_id,
                           std::string to_node_id, std::string to_pin_id) {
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
    graph.edges = {graph_edge("e_source_sink", "source_command",
                              std::string(command::kCommandOutputPinId), "sink_command",
                              std::string(command::kCommandInputPinId))};
    return graph;
}

}  // namespace

TEST_CASE("CommandRuntime contracts expose manifest schemas and pin types",
          "[command][unit][contract]") {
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
    REQUIRE(contains_text(node->parameter_schemas, command::kCommandSpecSchemaId));
    REQUIRE(contains_text(node->input_schemas, command::kCommandJsonSchemaId));
    REQUIRE(contains_text(node->output_schemas, command::kCommandJsonSchemaId));
    REQUIRE(contains_text(node->output_schemas, command::kCommandArtifactSchemaId));
    REQUIRE(std::any_of(node->input_modes.begin(), node->input_modes.end(),
                        [](const auto mode) { return mode == plugin::InputMode::kMemory; }));

    const auto schemas = command::command_schemas();
    const auto has_schema = [&](std::string_view name) {
        return std::any_of(schemas.begin(), schemas.end(), [&](const schema::Schema& candidate) {
            return candidate.name == name &&
                   schema::Schema::from_json(candidate.to_json()) == candidate;
        });
    };
    REQUIRE(has_schema(command::kCommandJsonSchemaId));
    REQUIRE(has_schema(command::kCommandArtifactSchemaId));
    REQUIRE(has_schema(command::kCommandSpecSchemaId));
    REQUIRE(std::any_of(schemas.begin(), schemas.end(), [](const schema::Schema& candidate) {
        return candidate.name == command::kCommandSpecSchemaId &&
               candidate.find_field("executable") != nullptr &&
               candidate.find_field("cache_identity") != nullptr &&
               candidate.find_field("output_as_artifact") != nullptr &&
               candidate.find_field("allow_path_traversal") != nullptr;
    }));

    const auto pin_types = command::command_pin_types();
    REQUIRE(pin_types.size() == 2);
    REQUIRE(std::any_of(pin_types.begin(), pin_types.end(), [](const auto& type) {
        return type.id == command::kCommandJsonTypeId &&
               type.schema_id == command::kCommandJsonSchemaId;
    }));
    REQUIRE(std::any_of(pin_types.begin(), pin_types.end(), [](const auto& type) {
        return type.id == command::kCommandArtifactTypeId &&
               type.schema_id == command::kCommandArtifactSchemaId;
    }));

    auto registry = command::command_type_registry();
    REQUIRE(registry.find_type(command::kCommandJsonTypeId) != nullptr);
    REQUIRE(registry.find_type(command::kCommandArtifactTypeId) != nullptr);
    const auto check =
        registry.check_connection(command::kCommandJsonTypeId, command::kCommandJsonTypeId);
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

TEST_CASE("CommandRuntime: preserves stderr without failing successful command",
          "[command][unit]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments = {"stderr-success", "{input}", "{output}"};

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{\"ok\":true}"));

    REQUIRE(result.ok());
    REQUIRE(result.stderr_text.find("non fatal warning") != std::string::npos);
}

TEST_CASE("CommandRuntime supports controlled stdin stdout JSON sidecar mode",
          "[command][unit][generic-cli]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments = {"stdin-stdout-json", "{payload.mode}"};
    spec.input_via_stdin = true;
    spec.output_from_stdout = true;
    command::CommandRuntime runtime;

    auto result = runtime.run(spec, bytes("{\"mode\":\"demo\",\"value\":7}"));

    REQUIRE(result.ok());
    auto parsed = nlohmann::json::parse(text(result.output_payload));
    CHECK(parsed.at("ok").get<bool>());
    CHECK(parsed.at("echo").at("value").get<int>() == 7);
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

TEST_CASE("CommandRuntime: spec validation rejects unsafe and incomplete contracts",
          "[command][unit][defensive]") {
    TempDir temp;
    auto base = success_spec(temp.root);

    auto require_invalid = [](const command::CommandSpec& spec, ErrorCode code,
                              std::string_view field_path) {
        const auto status = command::validate_command_spec(spec);
        REQUIRE_FALSE(status.ok());
        REQUIRE(status.code() == code);
        REQUIRE(status.field_path() == field_path);
        REQUIRE_FALSE(status.suggestion().empty());
    };

    auto spec = base;
    spec.executable.clear();
    require_invalid(spec, ErrorCode::kInvalidArgument, "executable");

    spec = base;
    spec.executable = mock_tool_path().string() + std::string("\0bad", 4);
    require_invalid(spec, ErrorCode::kInvalidArgument, "executable");

    spec = base;
    spec.output_pin_id.clear();
    require_invalid(spec, ErrorCode::kInvalidArgument, "output_pin_id");

    spec = base;
    spec.cache_identity = std::string("bad\0cache", 9);
    require_invalid(spec, ErrorCode::kInvalidArgument, "cache_identity");

    spec = base;
    spec.timeout = std::chrono::milliseconds(0);
    require_invalid(spec, ErrorCode::kInvalidArgument, "timeout");

    spec = base;
    spec.timeout = std::chrono::hours(25);
    require_invalid(spec, ErrorCode::kInvalidArgument, "timeout");

    spec = base;
    spec.max_stdout_bytes = 0;
    require_invalid(spec, ErrorCode::kInvalidArgument, "max_bytes");

    spec = base;
    spec.input_file = "../input.json";
    require_invalid(spec, ErrorCode::kInvalidArgument, "input_file");

    spec = base;
    spec.arguments = {"success", std::string("bad\0arg", 7)};
    require_invalid(spec, ErrorCode::kInvalidArgument, "arguments.1");

    spec = artifact_spec(temp.root);
    spec.output_artifact_media_type.clear();
    require_invalid(spec, ErrorCode::kInvalidArgument, "output_artifact_media_type");

    spec = artifact_spec(temp.root);
    spec.output_artifact_content_encoding.clear();
    require_invalid(spec, ErrorCode::kInvalidArgument, "output_artifact_content_encoding");

    spec = artifact_spec(temp.root);
    spec.output_artifact_media_type = std::string("bad\0media", 9);
    require_invalid(spec, ErrorCode::kInvalidArgument, "output_artifact");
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

TEST_CASE("CommandRuntime: rejects malformed JSON input before launch",
          "[command][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{"));

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.code() == ErrorCode::kJsonSyntax);
    REQUIRE(result.status.field_path() == "input");
}

TEST_CASE("CommandRuntime: rejects malformed JSON output from command",
          "[command][unit][defensive]") {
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

TEST_CASE("CommandRuntime: allows non-JSON output only when contract opts out",
          "[command][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments = {"plain-output", "{input}", "{output}"};
    spec.require_json_output = false;

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{}"));

    REQUIRE(result.ok());
    REQUIRE(text(result.output_payload) == "plain text output");
}

TEST_CASE("CommandRuntime: rejects oversized output payload", "[command][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments = {"large-output", "{input}", "{output}"};
    spec.require_json_output = false;
    spec.max_output_bytes = 16;

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{}"));

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.code() == ErrorCode::kResourceExhausted);
    REQUIRE(result.status.field_path() == "max_output_bytes");
}

TEST_CASE("CommandRuntime: preserves empty, spaced, and quoted arguments",
          "[command][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments = {"argv-json", "", "two words", "quoted\"value", "{output}"};

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{}"));

    REQUIRE(result.ok());
    const auto parsed = nlohmann::json::parse(text(result.output_payload));
    const auto args = parsed.at("args");
    REQUIRE(std::find(args.begin(), args.end(), "") != args.end());
    REQUIRE(std::find(args.begin(), args.end(), "two words") != args.end());
    REQUIRE(std::find(args.begin(), args.end(), "quoted\"value") != args.end());
}

TEST_CASE("CommandRuntime: keeps staging directory on successful command when requested",
          "[command][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.keep_staging_on_success = true;

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{}"));

    REQUIRE(result.ok());
    REQUIRE(result.kept_staging);
    REQUIRE(std::filesystem::exists(result.staging_directory));
    REQUIRE(std::filesystem::exists(result.output_path));
}

TEST_CASE("CommandRuntime: validates artifact output without loading payload",
          "[command][unit][artifact][defensive]") {
    TempDir temp;
    auto spec = artifact_spec(temp.root);

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{\"artifact\":true}"));

    REQUIRE(result.ok());
    REQUIRE(result.kept_staging);
    REQUIRE(result.output_payload.empty());
    REQUIRE(std::filesystem::exists(result.staging_directory));
    REQUIRE(std::filesystem::is_regular_file(result.output_path));
    REQUIRE(std::filesystem::file_size(result.output_path) > 0U);
}

TEST_CASE("CommandRuntime: rejects empty artifact output", "[command][unit][artifact][defensive]") {
    TempDir temp;
    auto spec = artifact_spec(temp.root);
    spec.arguments = {"empty-artifact", "{input}", "{output}"};

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{}"));

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.code() == ErrorCode::kInvalidArgument);
    REQUIRE(result.status.field_path() == "output_file");
}

TEST_CASE("CommandRuntime: rejects artifact output path traversal even for trusted command specs",
          "[command][unit][artifact][defensive]") {
    TempDir temp;
    auto spec = artifact_spec(temp.root);
    spec.output_file = "../artifact_output.bin";
    spec.allow_path_traversal = true;

    command::CommandRuntime runtime;
    auto result = runtime.run(spec, bytes("{}"));

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.code() == ErrorCode::kInvalidArgument);
    REQUIRE(result.status.field_path() == "output_file");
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

TEST_CASE("CommandRuntime: FileStaging supports explicit binary contracts",
          "[command][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.require_json_input = false;
    spec.require_json_output = false;

    command::FileStaging staging;
    auto area = staging.prepare(spec, bytes("raw-bytes"));

    REQUIRE(area.ok());
    REQUIRE(std::filesystem::exists(area.value().input_path));

    {
        std::ofstream output(area.value().output_path, std::ios::binary | std::ios::trunc);
        output << "raw-output";
    }

    auto payload = staging.read_output(spec, area.value());
    REQUIRE(payload.ok());
    REQUIRE(text(payload.value()) == "raw-output");
    REQUIRE(staging.cleanup(area.value()).ok());
    REQUIRE(staging.cleanup(area.value()).ok());
}

TEST_CASE("CommandRuntime: ProcessRunner rejects impossible launch requests",
          "[command][unit][defensive]") {
    TempDir temp;
    command::ProcessRunner runner;

    command::ProcessRunRequest request;
    request.working_directory = temp.root;
    auto empty_executable = runner.run(request);
    REQUIRE(empty_executable.is_error());
    REQUIRE(empty_executable.status().code() == ErrorCode::kInvalidArgument);
    REQUIRE(empty_executable.status().field_path() == "executable");

    request.executable = mock_tool_path();
    request.timeout = std::chrono::milliseconds(0);
    auto bad_timeout = runner.run(request);
    REQUIRE(bad_timeout.is_error());
    REQUIRE(bad_timeout.status().field_path() == "timeout");

    request.timeout = std::chrono::milliseconds(1000);
    request.working_directory = temp.root / "missing";
    auto missing_workdir = runner.run(request);
    REQUIRE(missing_workdir.is_error());
    REQUIRE(missing_workdir.status().field_path() == "working_directory");
}

TEST_CASE("CommandSpec: round trips through JSON and validates decoded spec", "[command][unit]") {
    TempDir temp;
    auto spec = artifact_spec(temp.root);
    spec.arguments.push_back("--flag");
    spec.keep_staging_on_failure = true;

    const auto encoded = command::command_spec_to_json(spec);
    auto decoded = command::command_spec_from_json(encoded);

    REQUIRE(decoded.ok());
    REQUIRE(decoded.value().executable == spec.executable);
    REQUIRE(decoded.value().arguments == spec.arguments);
    REQUIRE(decoded.value().staging_root == spec.staging_root);
    REQUIRE(decoded.value().output_as_artifact);
    REQUIRE(decoded.value().output_artifact_media_type == spec.output_artifact_media_type);
    REQUIRE(decoded.value().output_artifact_content_encoding ==
            spec.output_artifact_content_encoding);
    REQUIRE(decoded.value().keep_staging_on_failure);
}

TEST_CASE("CommandSpec: JSON decoder reports syntax and schema errors",
          "[command][unit][defensive]") {
    auto malformed = command::command_spec_from_json("{");
    REQUIRE(malformed.is_error());
    REQUIRE(malformed.status().code() == ErrorCode::kJsonSyntax);

    auto wrong_type = command::command_spec_from_json(R"({"arguments":"not-array"})");
    REQUIRE(wrong_type.is_error());
    REQUIRE(wrong_type.status().code() == ErrorCode::kParseError);

    auto invalid_spec = command::command_spec_from_json(R"({"executable":""})");
    REQUIRE(invalid_spec.is_error());
    REQUIRE(invalid_spec.status().code() == ErrorCode::kInvalidArgument);
    REQUIRE(invalid_spec.status().field_path() == "executable");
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
    REQUIRE(ctx.has_data("sink_command", std::string(command::kCommandOutputPinId),
                         std::string(command::kCommandJsonSchemaId),
                         std::string(command::kCommandJsonTypeId)));
    const auto payload = ctx.get_data("sink_command", std::string(command::kCommandOutputPinId),
                                      std::string(command::kCommandJsonSchemaId),
                                      std::string(command::kCommandJsonTypeId));
    const auto parsed = nlohmann::json::parse(text(payload));
    REQUIRE(parsed.at("echo").at("echo").at("seed").get<int>() == 7);
}

TEST_CASE("CommandRuntime adapter: executes command node from ExecutionPlan",
          "[command][unit][runtime]") {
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

TEST_CASE("CommandRuntime adapter: publishes artifact descriptor into RunContext",
          "[command][unit][runtime][artifact][provenance]") {
    TempDir temp;
    auto spec = artifact_spec(temp.root);
    command::CommandRuntimeOptions options;
    options.specs_by_node_id["external_command_artifact"] = spec;
    options.default_inputs_by_node_id["external_command_artifact"] = bytes("{\"bearing_deg\":12}");

    runtime::NodeExecutorRegistry registry;
    REQUIRE(command::install_command_node_executor(registry, options).ok());

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    runtime::RunContext ctx("run-command-artifact", "command-runtime");
    const auto snapshot_path = temp.root / "command_artifact_snapshot.json";
    ctx.set_run_snapshot_path(snapshot_path);
    const auto plan = command_artifact_plan();
    auto result = executor.execute(plan, ctx);

    INFO(diagnostics_text(ctx.diagnostic_sink().collect_all()));
    REQUIRE(result.all_succeeded);
    REQUIRE(ctx.has_data("external_command_artifact", "output",
                         std::string(command::kCommandArtifactSchemaId),
                         std::string(command::kCommandArtifactTypeId)));
    const auto payload = ctx.get_data("external_command_artifact", "output",
                                      std::string(command::kCommandArtifactSchemaId),
                                      std::string(command::kCommandArtifactTypeId));
    const auto descriptor = nlohmann::json::parse(text(payload));
    REQUIRE(descriptor.at("kind").get<std::string>() == "openocean.artifact_descriptor");
    REQUIRE(descriptor.at("descriptor_version").get<std::uint32_t>() == 1U);
    const auto& artifact = descriptor.at("artifact");
    REQUIRE(artifact.at("artifact_id").get<std::string>() == "external_command_artifact.output");
    REQUIRE(artifact.at("schema_id").get<std::string>() == command::kCommandArtifactSchemaId);
    REQUIRE(artifact.at("schema_version").get<std::string>() == "1");
    REQUIRE(artifact.at("media_type").get<std::string>() ==
            "application/vnd.openocean.mock-artifact");
    REQUIRE(artifact.at("artifact_uri").get<std::string>() ==
            "artifact://command/external_command_artifact/output");
    REQUIRE(artifact.at("digest").get<std::string>().rfind("openocean-fp256:", 0U) == 0U);
    REQUIRE(artifact.at("size_bytes").get<std::uint64_t>() > 0U);
    REQUIRE(artifact.at("producer_plugin_id").get<std::string>() == command::kCommandPluginId);
    REQUIRE(artifact.at("producer_plugin_version").get<std::string>() ==
            "mock-command-artifact-v1");

    const auto& transport = descriptor.at("transport");
    REQUIRE(transport.at("kind").get<std::string>() == "file");
    REQUIRE(transport.at("root_id").get<std::string>() == "command.staging_directory");
    REQUIRE(transport.at("path").get<std::string>() == "artifact_output.bin");
    REQUIRE(transport.at("content_encoding").get<std::string>() == "binary");
    REQUIRE(descriptor.at("attributes").at("command.staging_kept").get<std::string>() == "true");

    REQUIRE(ctx.last_run_snapshot_status().ok());
    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    const auto snapshot = std::move(read).value();
    const auto* node_record = find_snapshot_node(snapshot, "external_command_artifact");
    REQUIRE(node_record != nullptr);
    REQUIRE(node_record->attributes.at("artifact.output.output.transport.kind") == "file");
    REQUIRE(node_record->attributes.at("artifact.output.output.media_type") ==
            "application/vnd.openocean.mock-artifact");
    REQUIRE(std::any_of(snapshot.outputs.begin(), snapshot.outputs.end(), [](const auto& output) {
        return output.node_id == "external_command_artifact" && output.pin_id == "output" &&
               output.content_type == "application/vnd.openocean.artifact-descriptor+json" &&
               output.artifact_uri == "artifact://command/external_command_artifact/output";
    }));
}

TEST_CASE("CommandRuntime adapter: emits diagnostic on command failure",
          "[command][unit][runtime]") {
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

TEST_CASE("CommandRuntime adapter: rejects missing specs and invalid output contracts",
          "[command][unit][runtime][defensive]") {
    TempDir temp;

    SECTION("empty default manifest id") {
        runtime::NodeExecutorRegistry registry;
        command::CommandRuntimeOptions options;
        options.default_manifest_node_id.clear();
        const auto status = command::install_command_node_executor(registry, options);
        REQUIRE_FALSE(status.ok());
        REQUIRE(status.field_path() == "default_manifest_node_id");
    }

    SECTION("duplicate executor registration") {
        runtime::NodeExecutorRegistry registry;
        command::CommandRuntimeOptions options;
        options.specs_by_node_id["external_command"] = success_spec(temp.root);
        REQUIRE(command::install_command_node_executor(registry, options).ok());
        const auto status = command::install_command_node_executor(registry, options);
        REQUIRE_FALSE(status.ok());
        REQUIRE(status.field_path() == "manifest_node_id");
    }

    SECTION("no spec registered") {
        runtime::NodeExecutorRegistry registry;
        REQUIRE(command::install_command_node_executor(registry, {}).ok());
        runtime::DAGExecutor executor;
        executor.set_node_executor_registry(&registry);
        runtime::RunContext ctx("run-command-no-spec", "command-runtime");
        auto plan = command_plan();
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(), "OO-COMMAND-SPEC-001"));
    }

    SECTION("output pin is not declared") {
        command::CommandRuntimeOptions options;
        auto spec = success_spec(temp.root);
        spec.output_pin_id = "missing_output";
        options.specs_by_node_id["external_command"] = spec;
        runtime::NodeExecutorRegistry registry;
        REQUIRE(command::install_command_node_executor(registry, options).ok());
        runtime::DAGExecutor executor;
        executor.set_node_executor_registry(&registry);
        runtime::RunContext ctx("run-command-output-pin", "command-runtime");
        auto result = executor.execute(command_plan(), ctx);
        REQUIRE(result.failed == 1);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(), "OO-COMMAND-SPEC-001"));
    }
}

TEST_CASE("CommandRuntime adapter: validates command input bindings",
          "[command][unit][runtime][defensive]") {
    TempDir temp;
    command::CommandRuntimeOptions options;
    options.specs_by_node_id["external_command"] = success_spec(temp.root);

    runtime::NodeExecutorRegistry registry;
    REQUIRE(command::install_command_node_executor(registry, options).ok());
    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);

    SECTION("multiple input pins are rejected") {
        auto plan = command_plan();
        plan.nodes.front().inputs.push_back(output_pin("input_a"));
        plan.nodes.front().inputs.push_back(output_pin("input_b"));
        runtime::RunContext ctx("run-command-multi-input", "command-runtime");
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        const auto diagnostics = ctx.diagnostic_sink().collect_all();
        INFO(diagnostics_text(diagnostics));
        REQUIRE(has_diagnostic_code(diagnostics, "OO-COMMAND-SPEC-001"));
    }

    SECTION("single input pin without binding is rejected") {
        auto plan = command_plan();
        plan.nodes.front().inputs.push_back(output_pin(std::string(command::kCommandInputPinId)));
        runtime::RunContext ctx("run-command-missing-binding", "command-runtime");
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        const auto diagnostics = ctx.diagnostic_sink().collect_all();
        INFO(diagnostics_text(diagnostics));
        REQUIRE(has_diagnostic_code(diagnostics, "OO-COMMAND-RUNTIME-001"));
    }

    SECTION("exec socket remains on the Framework control plane") {
        auto plan = command_plan();
        auto data_input = output_pin(std::string(command::kCommandInputPinId));
        compiler::PlanPinContract exec_input;
        exec_input.pin_id = "in";
        exec_input.kind = blueprint::PinKind::kExec;
        plan.nodes.front().inputs = {exec_input, data_input};

        command::CommandRuntimeOptions exec_options;
        exec_options.specs_by_node_id["external_command"] = success_spec(temp.root);
        exec_options.default_inputs_by_node_id["external_command"] = bytes("{\"value\":2}");
        runtime::NodeExecutorRegistry exec_registry;
        REQUIRE(command::install_command_node_executor(exec_registry, exec_options).ok());
        runtime::DAGExecutor exec_executor;
        exec_executor.set_node_executor_registry(&exec_registry);
        runtime::RunContext exec_context("run-command-exec-input", "command-runtime");

        const auto exec_result = exec_executor.execute(plan, exec_context);

        REQUIRE(exec_result.all_succeeded);
        REQUIRE(exec_context.has_data("external_command", "output", "CommandJson", "command.json"));
    }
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
    REQUIRE(std::any_of(snapshot.cache_records.begin(), snapshot.cache_records.end(),
                        [](const auto& record) {
                            return record.node_id == "external_command" && record.outcome == "hit";
                        }));
    REQUIRE(std::any_of(snapshot.outputs.begin(), snapshot.outputs.end(), [](const auto& output) {
        return output.node_id == "external_command" && output.pin_id == "output" &&
               output.digest.size() == 64;
    }));
}

TEST_CASE("ProcessRunner owns descendants after timeout and normal parent exit",
          "[command][unit][process-tree]") {
    TempDir temp;
    for (const auto* mode : {"tree-timeout", "tree-exit"}) {
        const auto marker = temp.root / mode;
        command::ProcessRunRequest request;
        request.executable = mock_tool_path();
        request.arguments = {mode, marker.string()};
        request.working_directory = temp.root;
        request.timeout = std::chrono::milliseconds(500);
        const auto started = std::chrono::steady_clock::now();
        const auto result = command::ProcessRunner{}.run(request);
        REQUIRE(result.ok());
        CHECK(result.value().timed_out == (std::string(mode) == "tree-timeout"));
        CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(3));
        REQUIRE(std::filesystem::exists(marker.string() + ".started"));
        std::this_thread::sleep_for(std::chrono::milliseconds(1700));
        CHECK_FALSE(std::filesystem::exists(marker));
    }
}

TEST_CASE("ProcessRunner cancellation stops owned descendants", "[command][unit][process-tree]") {
    TempDir temp;
    const auto marker = temp.root / "cancelled-child";
    command::ProcessRunRequest request;
    request.executable = mock_tool_path();
    request.arguments = {"tree-timeout", marker.string()};
    request.working_directory = temp.root;
    request.timeout = std::chrono::seconds(10);
    concurrency::CancellationTokenSource cancelled;
    request.cancellation = cancelled.token();
    std::jthread trigger([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        cancelled.cancel();
    });
    const auto started = std::chrono::steady_clock::now();
    const auto result = command::ProcessRunner{}.run(request);
    REQUIRE(result.is_error());
    CHECK(result.status().code() == ErrorCode::kCancelled);
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(3));
    REQUIRE(std::filesystem::exists(marker.string() + ".started"));
    std::this_thread::sleep_for(std::chrono::milliseconds(1700));
    CHECK_FALSE(std::filesystem::exists(marker));
}

TEST_CASE("One-shot commands share admission with pooled workers",
          "[command][unit][worker-budget]") {
    TempDir temp;
    auto budget = std::make_shared<process::ProcessWorkerBudget>(1);
    auto reserved =
        budget->acquire(budget.get(), std::chrono::steady_clock::now() + std::chrono::seconds(1));
    REQUIRE(reserved.ok());
    auto held = std::move(reserved).value();
    command::ProcessRunRequest request;
    request.executable = mock_tool_path();
    request.arguments = {"tree-exit", (temp.root / "blocked").string()};
    request.working_directory = temp.root;
    request.worker_budget = budget;
    request.budget_owner = &request;
    concurrency::CancellationTokenSource cancelled;
    request.cancellation = cancelled.token();
    auto waiting =
        std::async(std::launch::async, [&] { return command::ProcessRunner{}.run(request); });
    CHECK(waiting.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout);
    cancelled.cancel();
    CHECK(waiting.get().status().code() == ErrorCode::kCancelled);
    CHECK_FALSE(std::filesystem::exists(temp.root / "blocked.started"));
    held = process::ProcessWorkerPermit{};
    request.cancellation = concurrency::CancellationToken{};
    request.arguments = {"sleep", "0"};
    CHECK(command::ProcessRunner{}.run(request).ok());
    CHECK(budget->stats().active_workers == 0);
    CHECK(budget->stats().peak_workers == 1);
}

TEST_CASE("Command templates compile once and preserve literal payload text",
          "[command][structured]") {
    using namespace openocean::command;
    auto prepared = parse_legacy_command_arguments({"--x={payload.value}", "{input}", "{{input}}"});
    REQUIRE(prepared.ok());
    StagingArea area;
    area.input_path = "input.json";
    auto result = expand_command_arguments(prepared.value(), area,
                                           nlohmann::json{{"value", "{payload.other}"}});
    REQUIRE(result.ok());
    REQUIRE(result.value() ==
            std::vector<std::string>{"--x={payload.other}", "input.json", "{input.json}"});
    REQUIRE_FALSE(parse_legacy_command_arguments({"{payload.value"}).ok());
}
TEST_CASE("Structured command paths address literal dots and reject dual representations",
          "[command][structured]") {
    using namespace openocean::command;
    nlohmann::json encoded =
        nlohmann::json::array({{{"kind", "input"}, {"path", nlohmann::json::array({"a.b", 0})}}});
    auto argument = encoded.get<CommandArgument>();
    auto result = expand_command_arguments({argument}, {},
                                           nlohmann::json{{"a.b", nlohmann::json::array({42})}});
    REQUIRE(result.ok());
    REQUIRE(result.value() == std::vector<std::string>{"42"});
    nlohmann::json invalid = {{"executable", "model"},
                              {"arguments", nlohmann::json::array()},
                              {"argument_templates", nlohmann::json::array()},
                              {"required_capability", "command.structured_arguments.v1"}};
    REQUIRE_FALSE(command_spec_from_json(invalid.dump()).ok());
    REQUIRE_FALSE(expand_command_arguments({argument}, {}, nlohmann::json::object()).ok());
}
