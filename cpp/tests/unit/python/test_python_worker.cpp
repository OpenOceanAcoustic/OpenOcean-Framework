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
#include "openocean/compiler/graph_compiler.hpp"
#include "openocean/plugin/manifest.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/provenance/run_snapshot.hpp"
#include "openocean/python/python_worker.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"

#ifndef OO_PYTHON_EXECUTABLE_PATH
#define OO_PYTHON_EXECUTABLE_PATH ""
#endif

#ifndef OO_PYTHON_MOCK_WORKER_PATH
#define OO_PYTHON_MOCK_WORKER_PATH ""
#endif

using namespace openocean;

TEST_CASE("Python domain requests preserve private parameters and bounded grants",
          "[python][domain][protocol]") {
    python::PythonWorkerRequest request;
    request.request_id = "run:node";
    request.node_id = "node";
    request.resources = python::PythonResourceGrant{};
    request.parameters_json = R"({"numerical_step":2.0})";
    python::PythonDataRef output;
    output.schema_id = "domain.result";
    output.type_id = "domain.result.payload";
    request.output_contracts.emplace("result", output);
    auto encoded = python::python_worker_request_to_json(request);
    REQUIRE(encoded.ok());
    auto decoded = python::python_worker_request_from_json(encoded.value());
    REQUIRE(decoded.ok());
    REQUIRE(decoded.value().resources.has_value());
    CHECK(decoded.value().resources->threads == 1);
    CHECK(decoded.value().output_contracts.at("result").schema_id == "domain.result");
    REQUIRE(decoded.value().parameters.has_value());
    CHECK(decoded.value().parameters->at("numerical_step") == 2.0);
    request.resources->memory_bytes = 0;
    CHECK_FALSE(python::python_worker_request_to_json(request).ok());
    auto invalid = nlohmann::json::parse(encoded.value());
    invalid["resources"]["threads"] = -1;
    CHECK_FALSE(python::python_worker_request_from_json(invalid.dump()).ok());
    invalid["resources"]["threads"] = 1;
    invalid["parameters"] = nlohmann::json::array();
    CHECK_FALSE(python::python_worker_request_from_json(invalid.dump()).ok());
}

namespace {

struct TempDir {
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root = std::filesystem::temp_directory_path() /
               ("openocean_python_worker_" + std::to_string(stamp));
        std::filesystem::create_directories(root);
    }

    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    std::filesystem::path root;
};

python::DataPayload bytes(std::string_view text) {
    return python::DataPayload(text.begin(), text.end());
}

std::string text(const python::DataPayload& payload) {
    return std::string(payload.begin(), payload.end());
}

std::filesystem::path python_executable() {
    return std::filesystem::path(OO_PYTHON_EXECUTABLE_PATH);
}

std::filesystem::path mock_worker_script() {
    return std::filesystem::path(OO_PYTHON_MOCK_WORKER_PATH);
}

void require_python_available() {
    if (python_executable().empty() || mock_worker_script().empty()) {
        SKIP(
            "Python interpreter was not found by CMake; M09 worker integration tests skipped with "
            "diagnostic.");
    }
}

python::PythonWorkerSpec success_spec(const std::filesystem::path& staging_root,
                                      std::vector<std::string> arguments = {"echo"}) {
    require_python_available();
    python::PythonWorkerSpec spec;
    spec.python_executable = python_executable();
    spec.worker_script = mock_worker_script();
    spec.arguments = std::move(arguments);
    spec.staging_root = staging_root;
    spec.allowed_artifact_roots = {staging_root};
    spec.cache_identity = "mock-python-v1";
    spec.timeout = std::chrono::milliseconds(5000);
    return spec;
}

python::PythonDataRef json_ref(std::string_view payload = R"({"range_m":1200})") {
    python::PythonDataRef ref;
    ref.schema_id = std::string(python::kPythonJsonSchemaId);
    ref.type_id = std::string(python::kPythonJsonTypeId);
    ref.contract_version = 1;
    ref.encoding = "json";
    ref.payload = bytes(payload);
    return ref;
}

python::PythonWorkerRequest request_with_input(std::string request_id = "run-001") {
    python::PythonWorkerRequest request;
    request.request_id = std::move(request_id);
    request.node_id = "python_node";
    request.manifest_node_id = std::string(python::kPythonExternalNodeId);
    request.adapter_id = "mock-python-v1";
    request.inputs.emplace(std::string(python::kPythonInputPinId), json_ref());
    return request;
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
                                 [&](const auto& node) { return node.node_id == node_id; });
    return it == snapshot.nodes.end() ? nullptr : &(*it);
}

blueprint::Pin graph_input_pin() {
    blueprint::Pin pin;
    pin.id = std::string(python::kPythonInputPinId);
    pin.display_name = "Input";
    pin.direction = blueprint::PinDirection::kInput;
    pin.kind = blueprint::PinKind::kData;
    pin.schema_id = std::string(python::kPythonJsonSchemaId);
    pin.type_id = std::string(python::kPythonJsonTypeId);
    pin.contract_version = 1;
    return pin;
}

blueprint::Pin graph_output_pin() {
    blueprint::Pin pin;
    pin.id = std::string(python::kPythonOutputPinId);
    pin.display_name = "Output";
    pin.direction = blueprint::PinDirection::kOutput;
    pin.kind = blueprint::PinKind::kData;
    pin.schema_id = std::string(python::kPythonJsonSchemaId);
    pin.type_id = std::string(python::kPythonJsonTypeId);
    pin.contract_version = 1;
    return pin;
}

blueprint::Node graph_python_node(std::string id, std::string adapter_id) {
    blueprint::Node node;
    node.id = std::move(id);
    node.manifest_node_id = std::string(python::kPythonExternalNodeId);
    node.display_name = "Python Worker";
    node.plugin_id = std::string(python::kPythonPluginId);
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

blueprint::Graph python_blueprint_graph() {
    blueprint::Graph graph;
    graph.id = "python_worker_blueprint_e2e";

    auto source = graph_python_node("source_python", "mock-python-v1");
    source.outputs.push_back(graph_output_pin());

    auto sink = graph_python_node("sink_python", "mock-python-v1");
    sink.inputs.push_back(graph_input_pin());
    sink.outputs.push_back(graph_output_pin());

    graph.nodes = {source, sink};
    graph.edges = {graph_edge("e_source_sink", "source_python",
                              std::string(python::kPythonOutputPinId), "sink_python",
                              std::string(python::kPythonInputPinId))};
    return graph;
}

compiler::ExecutionPlan single_python_plan(std::string plan_id, std::string node_id,
                                           std::string adapter_id) {
    compiler::PlanNode node;
    node.node_id = std::move(node_id);
    node.manifest_node_id = std::string(python::kPythonExternalNodeId);
    node.plugin_id = std::string(python::kPythonPluginId);
    node.adapter_id = std::move(adapter_id);
    node.outputs.push_back({std::string(python::kPythonOutputPinId),
                            std::string(python::kPythonJsonSchemaId),
                            1,
                            std::string(python::kPythonJsonTypeId),
                            {},
                            {}});

    compiler::ExecutionPlan plan;
    plan.id = std::move(plan_id);
    plan.graph_id = plan.id + "_graph";
    plan.nodes = {node};
    plan.topological_order = {node.node_id};
    return plan;
}

compiler::PlanPinContract plan_input_pin(
    std::string pin_id = std::string(python::kPythonInputPinId)) {
    return compiler::PlanPinContract{
        .pin_id = std::move(pin_id),
        .schema_id = std::string(python::kPythonJsonSchemaId),
        .contract_version = 1,
        .type_id = std::string(python::kPythonJsonTypeId),
        .adapter_id = {},
        .dataset_mapping_id = {},
        .kind = blueprint::PinKind::kData,
    };
}

}  // namespace

TEST_CASE("PythonWorker contracts expose manifest schemas and pin types",
          "[python][unit][contract]") {
    plugin::PluginManifestValidator validator;
    const auto manifest = python::python_plugin_manifest();
    const auto validation = validator.validate(manifest);
    INFO(diagnostics_text(validation.diagnostics));
    REQUIRE(validation.ok());
    REQUIRE(manifest.plugin_id == python::kPythonPluginId);
    REQUIRE(plugin::PluginManifest::from_json(manifest.to_json()) == manifest);

    const auto* node = manifest.find_node(python::kPythonExternalNodeId);
    REQUIRE(node != nullptr);
    REQUIRE(std::find(node->input_schemas.begin(), node->input_schemas.end(),
                      python::kPythonJsonSchemaId) != node->input_schemas.end());

    const auto schemas = python::python_schemas();
    REQUIRE(std::any_of(schemas.begin(), schemas.end(), [](const auto& schema) {
        return schema.name == python::kPythonJsonSchemaId &&
               schema::Schema::from_json(schema.to_json()) == schema;
    }));
    REQUIRE(std::any_of(schemas.begin(), schemas.end(), [](const auto& schema) {
        return schema.name == python::kPythonWorkerSpecSchemaId &&
               schema.find_field("python_executable") != nullptr &&
               schema.find_field("worker_script") != nullptr &&
               schema.find_field("cache_identity") != nullptr;
    }));

    auto registry = python::python_type_registry();
    REQUIRE(registry.find_type(python::kPythonJsonTypeId) != nullptr);
    REQUIRE(registry.check_connection(python::kPythonJsonTypeId, python::kPythonJsonTypeId).ok());
}

TEST_CASE("PythonPipeContract: round trips explicit stdio pipe contract",
          "[python][unit][contract]") {
    python::PythonPipeContract contract;
    contract.max_message_bytes = 4096;

    const auto encoded = python::python_pipe_contract_to_json(contract);
    auto decoded = python::python_pipe_contract_from_json(encoded);

    REQUIRE(decoded.ok());
    REQUIRE(decoded.value().transport == python::kPythonPipeTransport);
    REQUIRE(decoded.value().request_stream == python::kPythonPipeRequestStream);
    REQUIRE(decoded.value().response_stream == python::kPythonPipeResponseStream);
    REQUIRE(decoded.value().error_stream == python::kPythonPipeErrorStream);
    REQUIRE(decoded.value().framing == python::kPythonPipeFraming);
    REQUIRE(decoded.value().encoding == python::kPythonPipeEncoding);
    REQUIRE(decoded.value().stderr_policy == python::kPythonPipeStderrPolicy);
    REQUIRE(decoded.value().protocol_version == python::kPythonProtocolVersion);
    REQUIRE(decoded.value().max_message_bytes == 4096);
}

TEST_CASE("PythonPipeContract: rejects unsupported transport", "[python][unit][defensive]") {
    python::PythonPipeContract contract;
    contract.transport = "argv";

    auto status = python::validate_python_pipe_contract(contract);

    REQUIRE_FALSE(status.ok());
    REQUIRE(status.code() == ErrorCode::kInvalidArgument);
    REQUIRE(status.field_path() == "pipe_contract.transport");
}

TEST_CASE("PythonPipeContract: rejects every unsupported protocol field",
          "[python][unit][defensive]") {
    auto assert_invalid = [](python::PythonPipeContract contract, std::string_view field_path) {
        auto status = python::validate_python_pipe_contract(contract);
        REQUIRE_FALSE(status.ok());
        const bool expected_code = status.code() == ErrorCode::kInvalidArgument ||
                                   status.code() == ErrorCode::kPluginVersionMismatch;
        REQUIRE(expected_code);
        REQUIRE(status.field_path() == field_path);
        REQUIRE_FALSE(status.suggestion().empty());
    };

    auto contract = python::PythonPipeContract{};
    contract.request_stream = "file";
    assert_invalid(contract, "pipe_contract.request_stream");

    contract = python::PythonPipeContract{};
    contract.response_stream = "file";
    assert_invalid(contract, "pipe_contract.response_stream");

    contract = python::PythonPipeContract{};
    contract.error_stream = "stdout";
    assert_invalid(contract, "pipe_contract.error_stream");

    contract = python::PythonPipeContract{};
    contract.framing = "raw";
    assert_invalid(contract, "pipe_contract.framing");

    contract = python::PythonPipeContract{};
    contract.encoding = "pickle";
    assert_invalid(contract, "pipe_contract.encoding");

    contract = python::PythonPipeContract{};
    contract.stderr_policy = "merge";
    assert_invalid(contract, "pipe_contract.stderr_policy");

    contract = python::PythonPipeContract{};
    contract.protocol_version = "openocean.python_worker.v0";
    assert_invalid(contract, "pipe_contract.protocol_version");

    contract = python::PythonPipeContract{};
    contract.max_message_bytes = 0;
    assert_invalid(contract, "pipe_contract.max_message_bytes");
}

TEST_CASE("PythonWorkerSpec: round trips through JSON and validates decoded spec",
          "[python][unit][contract]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.arguments.push_back("--flag");
    spec.environment["OO_MOCK_ENV"] = "alpha";
    spec.environment_spec.environment_id = "lab-python";
    spec.environment_spec.python_executable = spec.python_executable;
    spec.environment_spec.environment["OO_ENV_A"] = "resolver-alpha";
    spec.environment_spec.python_path_entries = {temp.root};

    const auto encoded = python::python_worker_spec_to_json(spec);
    auto decoded = python::python_worker_spec_from_json(encoded);

    REQUIRE(decoded.ok());
    REQUIRE(decoded.value().python_executable == spec.python_executable);
    REQUIRE(decoded.value().worker_script == spec.worker_script);
    REQUIRE(decoded.value().arguments == spec.arguments);
    REQUIRE(decoded.value().environment.at("OO_MOCK_ENV") == "alpha");
    REQUIRE(decoded.value().environment_spec.environment_id == "lab-python");
    REQUIRE(decoded.value().environment_spec.environment.at("OO_ENV_A") == "resolver-alpha");
    REQUIRE(decoded.value().environment_spec.environment.at("OO_MOCK_ENV") == "alpha");
    REQUIRE(decoded.value().pipe_contract.transport == python::kPythonPipeTransport);
    REQUIRE(decoded.value().pipe_contract.framing == python::kPythonPipeFraming);
    REQUIRE(decoded.value().cache_identity == spec.cache_identity);
}

TEST_CASE("PythonEnvResolver: resolves worker environment with stable fingerprint",
          "[python][unit][contract]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.environment_spec.environment_id = "env-a";
    spec.environment_spec.python_executable = spec.python_executable;
    spec.environment_spec.environment["OO_ENV_A"] = "alpha";
    spec.environment_spec.python_path_entries = {temp.root};
    spec.environment["OO_MOCK_ENV"] = "worker-override";

    python::PythonEnvResolver resolver;
    auto resolved = resolver.resolve_worker_environment(spec);
    auto second = resolver.resolve_worker_environment(spec);

    REQUIRE(resolved.ok());
    REQUIRE(second.ok());
    REQUIRE(resolved.value().environment_id == "env-a");
    REQUIRE(resolved.value().python_executable.is_absolute());
    REQUIRE(resolved.value().environment.at("OO_ENV_A") == "alpha");
    REQUIRE(resolved.value().environment.at("OO_MOCK_ENV") == "worker-override");
    REQUIRE(resolved.value().environment.at("PYTHONPATH").find(temp.root.filename().string()) !=
            std::string::npos);
    REQUIRE_FALSE(resolved.value().fingerprint.empty());
    REQUIRE(resolved.value().fingerprint == second.value().fingerprint);
}

TEST_CASE("PythonEnvResolver: rejects missing interpreter", "[python][unit][defensive]") {
    TempDir temp;
    python::PythonEnvironmentSpec spec;
    spec.environment_id = "missing-python";
    spec.python_executable = temp.root / "missing-python.exe";

    auto resolved = python::PythonEnvResolver{}.resolve(spec);

    REQUIRE_FALSE(resolved.ok());
    REQUIRE(resolved.status().code() == ErrorCode::kFileNotFound);
    REQUIRE(resolved.status().field_path() == "python_executable");
}

TEST_CASE("PythonWorkerSpec: effective cache identity includes environment facts",
          "[python][unit][cache][contract]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.environment_spec.environment_id = "env-a";
    spec.environment["OO_MOCK_ENV"] = "alpha";

    auto first = python::python_worker_effective_cache_identity(spec);
    auto second = python::python_worker_effective_cache_identity(spec);
    REQUIRE(first.ok());
    REQUIRE(second.ok());
    REQUIRE(first.value() == second.value());
    REQUIRE(first.value().find(spec.cache_identity + ":python-worker:") == 0);

    auto changed = spec;
    changed.environment_spec.environment_id = "env-b";
    auto changed_identity = python::python_worker_effective_cache_identity(changed);
    REQUIRE(changed_identity.ok());
    REQUIRE(changed_identity.value() != first.value());
}

TEST_CASE("PythonWorkerSpec: rejects missing required fields", "[python][unit][defensive]") {
    python::PythonWorkerSpec spec;
    auto status = python::validate_python_worker_spec(spec);

    REQUIRE_FALSE(status.ok());
    REQUIRE(status.code() == ErrorCode::kInvalidArgument);
    REQUIRE(status.field_path() == "python_executable");
}

TEST_CASE("PythonWorkerSpec: rejects invalid nested pipe protocol", "[python][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.pipe_contract.protocol_version = "openocean.python_worker.v0";

    auto status = python::validate_python_worker_spec(spec);

    REQUIRE_FALSE(status.ok());
    REQUIRE(status.code() == ErrorCode::kPluginVersionMismatch);
    REQUIRE(status.field_path() == "pipe_contract.protocol_version");
}

TEST_CASE("PythonWorkerSpec: rejects unsafe worker launch fields", "[python][unit][defensive]") {
    TempDir temp;
    auto base = success_spec(temp.root);

    auto assert_invalid = [](const python::PythonWorkerSpec& spec, ErrorCode code,
                             std::string_view field_path) {
        auto status = python::validate_python_worker_spec(spec);
        REQUIRE_FALSE(status.ok());
        REQUIRE(status.code() == code);
        REQUIRE(status.field_path() == field_path);
        REQUIRE_FALSE(status.suggestion().empty());
    };

    auto spec = base;
    spec.environment["BAD=KEY"] = "value";
    assert_invalid(spec, ErrorCode::kInvalidArgument, "environment.BAD=KEY");

    auto environment = base.environment_spec;
    environment.python_executable = base.python_executable;
    environment.environment_id.clear();
    auto environment_status = python::validate_python_environment_spec(environment);
    REQUIRE_FALSE(environment_status.ok());
    REQUIRE(environment_status.code() == ErrorCode::kInvalidArgument);
    REQUIRE(environment_status.field_path() == "environment_spec.environment_id");

    spec = base;
    spec.environment_spec.path_entries.push_back(temp.root / "missing-path-entry");
    assert_invalid(spec, ErrorCode::kFileNotFound, "environment_spec.path_entries.0");

    spec = base;
    spec.worker_script.clear();
    assert_invalid(spec, ErrorCode::kInvalidArgument, "worker_script");

    spec = base;
    spec.worker_script = temp.root / "missing_worker.py";
    assert_invalid(spec, ErrorCode::kFileNotFound, "worker_script");

    spec = base;
    spec.output_pin_id.clear();
    assert_invalid(spec, ErrorCode::kInvalidArgument, "output_pin_id");

    spec = base;
    spec.cache_identity.clear();
    assert_invalid(spec, ErrorCode::kInvalidArgument, "cache_identity");

    spec = base;
    spec.timeout = std::chrono::milliseconds(0);
    assert_invalid(spec, ErrorCode::kInvalidArgument, "timeout");

    spec = base;
    spec.max_message_bytes = 0;
    assert_invalid(spec, ErrorCode::kInvalidArgument, "pipe_contract.max_message_bytes");

    spec = base;
    spec.arguments = {std::string("bad\0arg", 7)};
    assert_invalid(spec, ErrorCode::kInvalidArgument, "arguments.0");

    spec = base;
    spec.allowed_artifact_roots = {std::filesystem::path("..") / "escape"};
    assert_invalid(spec, ErrorCode::kInvalidArgument, "allowed_artifact_roots.0");
}

TEST_CASE("PythonWorkerProtocol: round trips request and response envelopes",
          "[python][unit][contract]") {
    auto request = request_with_input();
    auto encoded_request = python::python_worker_request_to_json(request);
    REQUIRE(encoded_request.ok());
    auto decoded_request = python::python_worker_request_from_json(encoded_request.value());
    REQUIRE(decoded_request.ok());
    REQUIRE(decoded_request.value().request_id == request.request_id);
    REQUIRE(decoded_request.value().inputs.at("input").schema_id == python::kPythonJsonSchemaId);
    REQUIRE(nlohmann::json::parse(text(decoded_request.value().inputs.at("input").payload))
                .at("range_m")
                .get<int>() == 1200);

    python::PythonWorkerResponse response;
    response.request_id = request.request_id;
    response.ok = true;
    response.outputs.emplace(std::string(python::kPythonOutputPinId), json_ref(R"({"ok":true})"));
    auto encoded_response = python::python_worker_response_to_json(response);
    REQUIRE(encoded_response.ok());
    auto decoded_response = python::python_worker_response_from_json(encoded_response.value());
    REQUIRE(decoded_response.ok());
    REQUIRE(decoded_response.value().ok);
    REQUIRE(decoded_response.value().outputs.at("output").type_id == python::kPythonJsonTypeId);
}

TEST_CASE("PythonWorkerProtocol: rejects unsupported protocol version",
          "[python][unit][defensive]") {
    auto request = request_with_input();
    auto encoded = python::python_worker_request_to_json(request);
    REQUIRE(encoded.ok());
    auto object = nlohmann::json::parse(encoded.value());
    object["protocol"] = "openocean.python_worker.v0";

    auto decoded = python::python_worker_request_from_json(object.dump());

    REQUIRE_FALSE(decoded.ok());
    REQUIRE(decoded.status().code() == ErrorCode::kPluginVersionMismatch);
    REQUIRE(decoded.status().field_path() == "protocol");
}

TEST_CASE("PythonWorkerProtocol: rejects malformed request and response envelopes",
          "[python][unit][defensive]") {
    REQUIRE(python::python_pipe_contract_from_json("{").is_error());
    REQUIRE(python::python_worker_spec_from_json("{").is_error());

    auto bad_request = python::python_worker_request_to_json(python::PythonWorkerRequest{});
    REQUIRE(bad_request.is_error());
    REQUIRE(bad_request.status().field_path() == "request_id");

    auto request = request_with_input();
    request.kind = "inspect";
    auto wrong_kind_request = python::python_worker_request_to_json(request);
    REQUIRE(wrong_kind_request.is_error());
    REQUIRE(wrong_kind_request.status().field_path() == "kind");

    request = request_with_input();
    request.inputs["input"].payload = bytes("{");
    auto bad_payload_request = python::python_worker_request_to_json(request);
    REQUIRE(bad_payload_request.is_error());
    REQUIRE(bad_payload_request.status().code() == ErrorCode::kJsonSyntax);

    REQUIRE(python::python_worker_request_from_json("[]").status().code() ==
            ErrorCode::kTypeMismatch);
    REQUIRE(python::python_worker_request_from_json(
                R"({"protocol":"openocean.python_worker.v1","kind":"run"})")
                .status()
                .code() == ErrorCode::kFieldMissing);
    REQUIRE(
        python::python_worker_request_from_json(
            R"({"protocol":"openocean.python_worker.v1","kind":"bad","request_id":"r","node_id":"n"})")
            .status()
            .field_path() == "kind");

    python::PythonWorkerResponse response;
    auto empty_response = python::python_worker_response_to_json(response);
    REQUIRE(empty_response.is_error());
    REQUIRE(empty_response.status().field_path() == "request_id");

    response.request_id = "r";
    response.kind = "event";
    auto wrong_kind_response = python::python_worker_response_to_json(response);
    REQUIRE(wrong_kind_response.is_error());
    REQUIRE(wrong_kind_response.status().field_path() == "kind");

    response = {};
    response.request_id = "r";
    response.ok = true;
    response.outputs["output"] = json_ref("{");
    auto bad_payload_response = python::python_worker_response_to_json(response);
    REQUIRE(bad_payload_response.is_error());
    REQUIRE(bad_payload_response.status().code() == ErrorCode::kJsonSyntax);

    REQUIRE(python::python_worker_response_from_json("[]").status().code() ==
            ErrorCode::kTypeMismatch);
    REQUIRE(python::python_worker_response_from_json(
                R"({"protocol":"openocean.python_worker.v1","kind":"result"})")
                .status()
                .code() == ErrorCode::kFieldMissing);
}

TEST_CASE("PythonWorkerProtocol: validates artifact references and path roots",
          "[python][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);

    python::PythonDataRef ref;
    ref.schema_id = "TensorField";
    ref.type_id = "example.tensor_field";
    ref.contract_version = 1;
    ref.encoding = "npy_file";
    ref.path = "input_tensor.npy";
    ref.dtype = "float64";
    ref.shape = {128, 256};
    ref.sha256 = std::string(64, 'a');
    {
        std::ofstream artifact(temp.root / ref.path, std::ios::binary);
        artifact << "mock-npy";
    }
    REQUIRE(python::validate_python_data_ref(ref, spec, "inputs.tensor").ok());

    ref.path = "../escape.npy";
    auto status = python::validate_python_data_ref(ref, spec, "inputs.tensor");
    REQUIRE_FALSE(status.ok());
    REQUIRE(status.code() == ErrorCode::kInvalidArgument);
    REQUIRE(status.field_path() == "inputs.tensor.path");
}

TEST_CASE("PythonDataRef: rejects malformed inline and artifact payload metadata",
          "[python][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);

    auto assert_invalid = [&](python::PythonDataRef ref, ErrorCode code,
                              std::string_view field_path) {
        auto status = python::validate_python_data_ref(ref, spec, "inputs.x");
        REQUIRE_FALSE(status.ok());
        REQUIRE(status.code() == code);
        REQUIRE(status.field_path() == field_path);
    };

    auto ref = json_ref();
    ref.schema_id.clear();
    assert_invalid(ref, ErrorCode::kInvalidArgument, "inputs.x.schema_id");

    ref = json_ref();
    ref.type_id.clear();
    assert_invalid(ref, ErrorCode::kInvalidArgument, "inputs.x.type_id");

    ref = json_ref();
    ref.contract_version = 0;
    assert_invalid(ref, ErrorCode::kInvalidArgument, "inputs.x.contract_version");

    ref = json_ref();
    ref.encoding.clear();
    assert_invalid(ref, ErrorCode::kInvalidArgument, "inputs.x.encoding");

    ref = json_ref("{");
    assert_invalid(ref, ErrorCode::kJsonSyntax, "inputs.x.payload");

    ref = json_ref();
    ref.encoding = "pickle";
    assert_invalid(ref, ErrorCode::kInvalidArgument, "inputs.x.encoding");

    ref = json_ref();
    ref.encoding = "npy_file";
    assert_invalid(ref, ErrorCode::kInvalidArgument, "inputs.x.path");

    ref.path = "array.npy";
    assert_invalid(ref, ErrorCode::kInvalidArgument, "inputs.x.dtype");

    ref.dtype = "float64";
    assert_invalid(ref, ErrorCode::kInvalidArgument, "inputs.x.shape");

    ref.shape = {2, 3};
    assert_invalid(ref, ErrorCode::kFileNotFound, "inputs.x.path");

    spec.staging_root.clear();
    spec.allowed_artifact_roots.clear();
    assert_invalid(ref, ErrorCode::kInvalidArgument, "allowed_artifact_roots");
}

TEST_CASE("PythonProcess: runs mock worker and reads one NDJSON response",
          "[python][unit][runtime]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.environment["OO_MOCK_ENV"] = "isolated-a";

    python::PythonProcess process;
    auto result = process.run(spec, request_with_input());

    REQUIRE(result.ok());
    REQUIRE(result.exit_code == 0);
    REQUIRE(result.response.ok);
    const auto payload = result.response.outputs.at("output").payload;
    const auto parsed = nlohmann::json::parse(text(payload));
    REQUIRE(parsed.at("echo").at("range_m").get<int>() == 1200);
    REQUIRE(parsed.at("env").get<std::string>() == "isolated-a");
}

TEST_CASE("PythonProcess: isolates conflicting worker environments in parallel",
          "[python][unit][runtime][defensive]") {
    TempDir alpha;
    TempDir beta;
    auto spec_alpha = success_spec(alpha.root);
    auto spec_beta = success_spec(beta.root);
    spec_alpha.environment["OO_MOCK_ENV"] = "alpha";
    spec_beta.environment["OO_MOCK_ENV"] = "beta";
    spec_alpha.environment_spec.environment_id = "python-env-alpha";
    spec_beta.environment_spec.environment_id = "python-env-beta";

    python::PythonProcess process;
    python::PythonProcessResult result_alpha;
    python::PythonProcessResult result_beta;
    auto request_alpha = request_with_input("run-alpha");
    auto request_beta = request_with_input("run-beta");

    std::thread thread_alpha([&]() { result_alpha = process.run(spec_alpha, request_alpha); });
    std::thread thread_beta([&]() { result_beta = process.run(spec_beta, request_beta); });
    thread_alpha.join();
    thread_beta.join();

    REQUIRE(result_alpha.ok());
    REQUIRE(result_beta.ok());
    REQUIRE(nlohmann::json::parse(text(result_alpha.response.outputs.at("output").payload))
                .at("env")
                .get<std::string>() == "alpha");
    REQUIRE(nlohmann::json::parse(text(result_beta.response.outputs.at("output").payload))
                .at("env")
                .get<std::string>() == "beta");
}

TEST_CASE("PythonProcess: terminates timed out worker", "[python][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root, {"sleep", "2000"});
    spec.timeout = std::chrono::milliseconds(100);

    python::PythonProcess process;
    auto result = process.run(spec, request_with_input());

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.code() == ErrorCode::kTimeout);
    REQUIRE(result.timed_out);
}

TEST_CASE("PythonProcess: reports crashed worker with stderr", "[python][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root, {"crash"});

    python::PythonProcess process;
    auto result = process.run(spec, request_with_input());

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status.code() == ErrorCode::kPluginError);
    REQUIRE(result.stderr_text.find("mock python worker crashed") != std::string::npos);
}

TEST_CASE("PythonProcess: captures stderr without failing successful worker",
          "[python][unit][runtime]") {
    TempDir temp;
    auto spec = success_spec(temp.root, {"stderr-success"});

    python::PythonProcess process;
    auto result = process.run(spec, request_with_input());

    REQUIRE(result.ok());
    REQUIRE(result.response.ok);
    REQUIRE(result.stderr_text.find("non fatal python warning") != std::string::npos);
}

TEST_CASE("PythonProcess: rejects missing and mismatched worker responses",
          "[python][unit][defensive]") {
    TempDir temp;
    python::PythonProcess process;

    auto empty = process.run(success_spec(temp.root, {"empty"}), request_with_input());
    REQUIRE_FALSE(empty.ok());
    REQUIRE(empty.status.code() == ErrorCode::kJsonSyntax);
    REQUIRE(empty.status.field_path() == "stdout");

    auto mismatch =
        process.run(success_spec(temp.root, {"wrong-request-id"}), request_with_input());
    REQUIRE_FALSE(mismatch.ok());
    REQUIRE(mismatch.status.code() == ErrorCode::kInvalidArgument);
    REQUIRE(mismatch.status.field_path() == "request_id");
}

TEST_CASE("PythonWorkerBridge: rejects malformed worker response", "[python][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root, {"malformed"});
    python::PythonWorkerOptions options;
    options.specs_by_node_id["external_python"] = spec;

    runtime::NodeExecutorRegistry registry;
    REQUIRE(python::install_python_worker_node_executor(registry, options).ok());

    compiler::PlanNode node;
    node.node_id = "external_python";
    node.manifest_node_id = std::string(python::kPythonExternalNodeId);
    node.plugin_id = std::string(python::kPythonPluginId);
    node.adapter_id = spec.cache_identity;
    node.outputs.push_back({std::string(python::kPythonOutputPinId),
                            std::string(python::kPythonJsonSchemaId),
                            1,
                            std::string(python::kPythonJsonTypeId),
                            {},
                            {}});
    compiler::ExecutionPlan plan;
    plan.id = "python_malformed_plan";
    plan.graph_id = "python_malformed_graph";
    plan.nodes = {node};
    plan.topological_order = {node.node_id};

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    runtime::RunContext ctx("run-python-malformed", "python-worker");
    auto result = executor.execute(plan, ctx);

    REQUIRE(result.failed == 1);
    REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(), "OO-PYTHON-PROTOCOL-002"));
}

TEST_CASE("PythonWorkerBridge: rejects oversized response", "[python][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root, {"oversized"});
    spec.max_stdout_bytes = 128;
    spec.max_message_bytes = 128;
    python::PythonWorkerOptions options;
    options.specs_by_node_id["external_python"] = spec;

    runtime::NodeExecutorRegistry registry;
    REQUIRE(python::install_python_worker_node_executor(registry, options).ok());

    auto plan = single_python_plan("python_oversized_plan", "external_python", spec.cache_identity);
    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    runtime::RunContext ctx("run-python-oversized", "python-worker");
    auto result = executor.execute(plan, ctx);

    REQUIRE(result.failed == 1);
    REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(), "OO-PYTHON-RESOURCE-001"));
}

TEST_CASE("PythonWorkerBridge: rejects cache identity mismatch", "[python][unit][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    python::PythonWorkerOptions options;
    options.specs_by_node_id["external_python"] = spec;

    runtime::NodeExecutorRegistry registry;
    REQUIRE(python::install_python_worker_node_executor(registry, options).ok());

    auto plan = single_python_plan("python_cache_identity_plan", "external_python",
                                   "different-python-worker");
    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    runtime::RunContext ctx("run-python-cache-identity", "python-worker");
    auto result = executor.execute(plan, ctx);

    REQUIRE(result.failed == 1);
    REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(), "OO-PYTHON-SPEC-001"));
}

TEST_CASE("PythonWorkerBridge: rejects executor configuration and response contract failures",
          "[python][unit][runtime][defensive]") {
    TempDir temp;

    SECTION("empty default manifest id") {
        runtime::NodeExecutorRegistry registry;
        python::PythonWorkerOptions options;
        options.default_manifest_node_id.clear();
        const auto status = python::install_python_worker_node_executor(registry, options);
        REQUIRE_FALSE(status.ok());
        REQUIRE(status.field_path() == "default_manifest_node_id");
    }

    SECTION("duplicate executor registration") {
        runtime::NodeExecutorRegistry registry;
        python::PythonWorkerOptions options;
        options.specs_by_node_id["external_python"] = success_spec(temp.root);
        REQUIRE(python::install_python_worker_node_executor(registry, options).ok());
        const auto status = python::install_python_worker_node_executor(registry, options);
        REQUIRE_FALSE(status.ok());
        REQUIRE(status.field_path() == "manifest_node_id");
    }

    auto execute_with_spec = [&](python::PythonWorkerSpec spec, compiler::ExecutionPlan plan) {
        python::PythonWorkerOptions options;
        options.specs_by_node_id[plan.nodes.front().node_id] = std::move(spec);
        runtime::NodeExecutorRegistry registry;
        REQUIRE(python::install_python_worker_node_executor(registry, options).ok());
        runtime::DAGExecutor executor;
        executor.set_node_executor_registry(&registry);
        runtime::RunContext ctx("run-python-negative", "python-worker");
        auto result = executor.execute(plan, ctx);
        return std::pair{result, ctx.diagnostic_sink().collect_all()};
    };

    SECTION("no spec registered") {
        runtime::NodeExecutorRegistry registry;
        REQUIRE(python::install_python_worker_node_executor(registry, {}).ok());
        runtime::DAGExecutor executor;
        executor.set_node_executor_registry(&registry);
        runtime::RunContext ctx("run-python-no-spec", "python-worker");
        auto result = executor.execute(
            single_python_plan("python_no_spec", "external_python", "mock-python-v1"), ctx);
        REQUIRE(result.failed == 1);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(), "OO-PYTHON-SPEC-001"));
    }

    SECTION("plan is missing declared output pin") {
        auto spec = success_spec(temp.root);
        spec.output_pin_id = "missing_output";
        auto [result, diagnostics] = execute_with_spec(
            spec, single_python_plan("python_output_pin", "external_python", spec.cache_identity));
        REQUIRE(result.failed == 1);
        REQUIRE(has_diagnostic_code(diagnostics, "OO-PYTHON-SPEC-001"));
    }

    SECTION("worker returns ok=false diagnostics") {
        auto spec = success_spec(temp.root, {"okfalse"});
        auto [result, diagnostics] = execute_with_spec(
            spec, single_python_plan("python_okfalse", "external_python", spec.cache_identity));
        REQUIRE(result.failed == 1);
        REQUIRE(has_diagnostic_code(diagnostics, "OO-PYTHON-MOCK-FAIL"));
    }

    SECTION("worker omits declared output") {
        auto spec = success_spec(temp.root, {"missing-output"});
        auto [result, diagnostics] = execute_with_spec(
            spec,
            single_python_plan("python_missing_output", "external_python", spec.cache_identity));
        REQUIRE(result.failed == 1);
        REQUIRE(has_diagnostic_code(diagnostics, "OO-PYTHON-RUNTIME-001"));
    }

    SECTION("worker output contract mismatches plan") {
        auto spec = success_spec(temp.root, {"contract-mismatch"});
        auto [result, diagnostics] = execute_with_spec(
            spec,
            single_python_plan("python_contract_mismatch", "external_python", spec.cache_identity));
        REQUIRE(result.failed == 1);
        REQUIRE(has_diagnostic_code(diagnostics, "OO-PYTHON-RUNTIME-001"));
    }

    SECTION("artifact output references a missing file") {
        auto spec = success_spec(temp.root, {"bad-artifact"});
        auto plan =
            single_python_plan("python_bad_artifact", "external_python", spec.cache_identity);
        plan.nodes.front().outputs.front().schema_id = "TensorField";
        plan.nodes.front().outputs.front().type_id = "example.tensor_field";
        auto [result, diagnostics] = execute_with_spec(spec, plan);
        REQUIRE(result.failed == 1);
        REQUIRE(has_diagnostic_code(diagnostics, "OO-PYTHON-FILE-001"));
    }
}

TEST_CASE("PythonWorkerBridge: validates command input binding shape",
          "[python][unit][runtime][defensive]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    python::PythonWorkerOptions options;
    options.specs_by_node_id["external_python"] = spec;

    runtime::NodeExecutorRegistry registry;
    REQUIRE(python::install_python_worker_node_executor(registry, options).ok());
    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);

    SECTION("multiple unbound inputs are rejected") {
        auto plan =
            single_python_plan("python_multi_input", "external_python", spec.cache_identity);
        plan.nodes.front().inputs.push_back(plan_input_pin("input_a"));
        plan.nodes.front().inputs.push_back(plan_input_pin("input_b"));
        runtime::RunContext ctx("run-python-multi-input", "python-worker");
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(), "OO-PYTHON-RUNTIME-001"));
    }

    SECTION("single input without binding is rejected") {
        auto plan =
            single_python_plan("python_missing_binding", "external_python", spec.cache_identity);
        plan.nodes.front().inputs.push_back(plan_input_pin());
        runtime::RunContext ctx("run-python-missing-binding", "python-worker");
        auto result = executor.execute(plan, ctx);
        REQUIRE(result.failed == 1);
        REQUIRE(has_diagnostic_code(ctx.diagnostic_sink().collect_all(), "OO-PYTHON-RUNTIME-001"));
    }
}

TEST_CASE("PythonWorkerBridge: installs Runtime executor and writes RunContext output",
          "[python][unit][runtime]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    python::PythonWorkerOptions options;
    options.specs_by_node_id["external_python"] = spec;
    options.default_inputs_by_node_id["external_python"] = bytes(R"({"bearing_deg":42})");

    runtime::NodeExecutorRegistry registry;
    REQUIRE(python::install_python_worker_node_executor(registry, options).ok());

    compiler::PlanNode node;
    node.node_id = "external_python";
    node.manifest_node_id = std::string(python::kPythonExternalNodeId);
    node.plugin_id = std::string(python::kPythonPluginId);
    node.adapter_id = spec.cache_identity;
    node.outputs.push_back({std::string(python::kPythonOutputPinId),
                            std::string(python::kPythonJsonSchemaId),
                            1,
                            std::string(python::kPythonJsonTypeId),
                            {},
                            {}});
    compiler::ExecutionPlan plan;
    plan.id = "python_plan";
    plan.graph_id = "python_graph";
    plan.nodes = {node};
    plan.topological_order = {node.node_id};

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    runtime::RunContext ctx("run-python-adapter", "python-worker");
    auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(ctx.has_data("external_python", std::string(python::kPythonOutputPinId),
                         std::string(python::kPythonJsonSchemaId),
                         std::string(python::kPythonJsonTypeId)));
    const auto payload = ctx.get_data("external_python", std::string(python::kPythonOutputPinId),
                                      std::string(python::kPythonJsonSchemaId),
                                      std::string(python::kPythonJsonTypeId));
    REQUIRE(nlohmann::json::parse(text(payload)).at("echo").at("bearing_deg").get<int>() == 42);
}

TEST_CASE("PythonWorkerBridge: writes artifact descriptor payload into RunContext",
          "[python][unit][runtime][artifact][provenance]") {
    TempDir temp;
    auto spec = success_spec(temp.root, {"artifact"});
    python::PythonWorkerOptions options;
    options.specs_by_node_id["artifact_python"] = spec;
    options.default_inputs_by_node_id["artifact_python"] = bytes(R"({"bearing_deg":12})");

    runtime::NodeExecutorRegistry registry;
    REQUIRE(python::install_python_worker_node_executor(registry, options).ok());

    compiler::PlanNode node;
    node.node_id = "artifact_python";
    node.manifest_node_id = std::string(python::kPythonExternalNodeId);
    node.plugin_id = std::string(python::kPythonPluginId);
    node.adapter_id = spec.cache_identity;
    node.outputs.push_back({std::string(python::kPythonOutputPinId),
                            "TensorField",
                            1,
                            "example.tensor_field",
                            {},
                            {}});
    compiler::ExecutionPlan plan;
    plan.id = "python_artifact_plan";
    plan.graph_id = "python_artifact_graph";
    plan.nodes = {node};
    plan.topological_order = {node.node_id};

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    runtime::RunContext ctx("run-python-artifact", "python-worker");
    const auto snapshot_path = temp.root / "python_artifact_snapshot.json";
    ctx.set_run_snapshot_path(snapshot_path);
    auto result = executor.execute(plan, ctx);

    INFO(diagnostics_text(ctx.diagnostic_sink().collect_all()));
    REQUIRE(result.all_succeeded);
    const auto artifact_root =
        std::filesystem::path(ctx.node_provenance_attributes("artifact_python")
                                  .at("python.artifact_root"));
    const auto artifact_path = artifact_root / "artifact_output.npy";
    REQUIRE(std::filesystem::is_regular_file(artifact_path));
    const auto payload = ctx.get_data("artifact_python", std::string(python::kPythonOutputPinId),
                                      "TensorField", "example.tensor_field");
    const auto descriptor = nlohmann::json::parse(text(payload));
    REQUIRE(descriptor.at("kind").get<std::string>() == "openocean.artifact_descriptor");
    REQUIRE(descriptor.at("descriptor_version").get<std::uint32_t>() == 1U);
    const auto& artifact = descriptor.at("artifact");
    REQUIRE(artifact.at("artifact_id").get<std::string>() == "artifact_python.output");
    REQUIRE(artifact.at("schema_id").get<std::string>() == "TensorField");
    REQUIRE(artifact.at("schema_version").get<std::string>() == "1");
    REQUIRE(artifact.at("media_type").get<std::string>() == "application/x-npy");
    REQUIRE(artifact.at("artifact_uri").get<std::string>() ==
            "artifact://python/artifact_python/output");
    REQUIRE(artifact.at("digest").get<std::string>() ==
            "sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
    REQUIRE(artifact.at("size_bytes").get<std::uint64_t>() ==
            std::filesystem::file_size(artifact_path));
    REQUIRE(artifact.at("producer_node_id").get<std::string>() == "artifact_python");
    REQUIRE(artifact.at("producer_plugin_id").get<std::string>() == python::kPythonPluginId);
    REQUIRE_FALSE(artifact.at("producer_plugin_version").get<std::string>().empty());

    const auto& transport = descriptor.at("transport");
    REQUIRE(transport.at("kind").get<std::string>() == "file");
    REQUIRE(transport.at("root_id").get<std::string>() == "python.staging_root");
    REQUIRE(transport.at("path").get<std::string>() == "artifact_output.npy");
    REQUIRE(transport.at("content_encoding").get<std::string>() == "npy_file");
    REQUIRE(transport.at("mmap_hint").get<bool>());
    REQUIRE(transport.at("attributes").at("dtype").get<std::string>() == "float64");
    REQUIRE(transport.at("attributes").at("shape").get<std::string>() == "2,3");
    REQUIRE(transport.at("attributes").at("sha256").get<std::string>() ==
            "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
    REQUIRE(descriptor.at("attributes").at("python.type_id").get<std::string>() ==
            "example.tensor_field");

    REQUIRE(ctx.last_run_snapshot_status().ok());
    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    const auto snapshot = std::move(read).value();
    const auto* node_record = find_snapshot_node(snapshot, "artifact_python");
    REQUIRE(node_record != nullptr);
    REQUIRE(node_record->attributes.at("python.environment_id") == "default");
    REQUIRE_FALSE(node_record->attributes.at("python.environment_fingerprint").empty());
    REQUIRE(node_record->attributes.at("python.worker_script").find("python_mock_worker.py") !=
            std::string::npos);
    REQUIRE(node_record->attributes.at("python.pipe.transport") == python::kPythonPipeTransport);
    REQUIRE(node_record->attributes.at("python.output.output.encoding") == "npy_file");
    REQUIRE(node_record->attributes.at("python.output.output.path") == "artifact_output.npy");
    REQUIRE(node_record->attributes.at("artifact.output.output.transport.kind") == "file");
    REQUIRE(node_record->attributes.at("artifact.output.output.media_type") == "application/x-npy");
    REQUIRE(std::any_of(snapshot.outputs.begin(), snapshot.outputs.end(), [](const auto& output) {
        return output.node_id == "artifact_python" && output.pin_id == "output" &&
               output.content_type == "application/vnd.openocean.artifact-descriptor+json" &&
               output.artifact_uri == "artifact://python/artifact_python/output";
    }));
}

TEST_CASE("PythonWorkerBridge: cache hit restores Python provenance facts into RunSnapshot",
          "[python][unit][runtime][cache][provenance]") {
    TempDir temp;
    cache::FileCacheStore store((temp.root / "cache").string());

    auto spec = success_spec(temp.root);
    spec.environment_spec.environment_id = "env-cache-a";
    spec.environment["OO_MOCK_ENV"] = "cache-alpha";
    auto identity = python::python_worker_effective_cache_identity(spec);
    REQUIRE(identity.ok());
    auto plan =
        single_python_plan("python_cache_snapshot_plan", "external_python", identity.value());

    python::PythonWorkerOptions first_options;
    first_options.specs_by_node_id["external_python"] = spec;
    first_options.default_inputs_by_node_id["external_python"] = bytes(R"({"seed":99})");

    runtime::NodeExecutorRegistry first_registry;
    REQUIRE(python::install_python_worker_node_executor(first_registry, first_options).ok());
    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&first_registry);
    runtime::RunContext first_ctx("run-python-cache-write", "python-worker");
    first_ctx.set_cache_store(&store);
    auto first = executor.execute(plan, first_ctx);
    REQUIRE(first.all_succeeded);

    python::PythonWorkerOptions second_options;
    second_options.specs_by_node_id["external_python"] = success_spec(temp.root, {"crash"});
    runtime::NodeExecutorRegistry second_registry;
    REQUIRE(python::install_python_worker_node_executor(second_registry, second_options).ok());
    executor.set_node_executor_registry(&second_registry);
    runtime::RunContext second_ctx("run-python-cache-hit", "python-worker");
    second_ctx.set_cache_store(&store);
    const auto snapshot_path = temp.root / "python_cache_hit_snapshot.json";
    second_ctx.set_run_snapshot_path(snapshot_path);
    auto second = executor.execute(plan, second_ctx);

    REQUIRE(second.all_succeeded);
    REQUIRE(second.skipped_by_cache == 1);
    REQUIRE(second_ctx.last_run_snapshot_status().ok());

    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(snapshot_path);
    REQUIRE(read.ok());
    const auto snapshot = std::move(read).value();
    REQUIRE(std::any_of(snapshot.cache_records.begin(), snapshot.cache_records.end(),
                        [](const auto& record) {
                            return record.node_id == "external_python" && record.outcome == "hit";
                        }));
    const auto* node_record = find_snapshot_node(snapshot, "external_python");
    REQUIRE(node_record != nullptr);
    REQUIRE(node_record->skipped_by_cache);
    REQUIRE(node_record->attributes.at("python.environment_id") == "env-cache-a");
    REQUIRE(node_record->attributes.at("python.effective_cache_identity") == identity.value());
    REQUIRE(node_record->attributes.at("python.output.output.encoding") == "json");
}

TEST_CASE("PythonWorker smoke: compiles and runs connected Blueprint Python.External nodes",
          "[python][unit][blueprint][runtime][smoke]") {
    TempDir temp;
    auto graph = python_blueprint_graph();
    compiler::GraphCompiler compiler(python::python_type_registry());
    auto compiled = compiler.compile(graph);
    INFO(diagnostics_text(compiled.diagnostics));
    REQUIRE(compiled.ok());
    REQUIRE(compiled.plan.has_value());

    python::PythonWorkerOptions options;
    options.specs_by_node_id["source_python"] = success_spec(temp.root);
    options.specs_by_node_id["sink_python"] = success_spec(temp.root);
    options.default_inputs_by_node_id["source_python"] = bytes(R"({"seed":7})");

    runtime::NodeExecutorRegistry registry;
    REQUIRE(python::install_python_worker_node_executor(registry, options).ok());

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    runtime::RunContext ctx("run-python-blueprint-smoke", graph.id);
    auto result = executor.execute(*compiled.plan, ctx);

    INFO(diagnostics_text(ctx.diagnostic_sink().collect_all()));
    REQUIRE(result.all_succeeded);
    const auto payload = ctx.get_data("sink_python", std::string(python::kPythonOutputPinId),
                                      std::string(python::kPythonJsonSchemaId),
                                      std::string(python::kPythonJsonTypeId));
    const auto parsed = nlohmann::json::parse(text(payload));
    REQUIRE(parsed.at("echo").at("echo").at("seed").get<int>() == 7);
}

TEST_CASE("Python worker cleanup owns descendants and inherited pipes",
          "[python][unit][process-tree]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    const auto script = temp.root / "descendant.py";
    std::ofstream(script) << R"PY(import subprocess, sys, pathlib, time
marker = sys.argv[1]
subprocess.Popen([sys.executable, '-c', 'import pathlib,sys,time; time.sleep(1.5); pathlib.Path(sys.argv[1]).write_text("survived")', marker])
pathlib.Path(marker + '.started').write_text('spawned')
if sys.argv[2] == 'timeout': time.sleep(15)
)PY";
    spec.worker_script = script;
    spec.timeout = std::chrono::milliseconds(500);
    for (const auto* mode : {"timeout", "exit"}) {
        const auto marker = temp.root / mode;
        spec.arguments = {marker.string(), mode};
        const auto started = std::chrono::steady_clock::now();
        const auto result = python::PythonProcess{}.run(spec, request_with_input());
        CHECK_FALSE(result.ok());
        CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(3));
        REQUIRE(std::filesystem::exists(marker.string() + ".started"));
        std::this_thread::sleep_for(std::chrono::milliseconds(1700));
        CHECK_FALSE(std::filesystem::exists(marker));
    }
}

TEST_CASE("Python timeout includes a blocked stdin writer", "[python][unit][process-tree]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.worker_script = temp.root / "ignore_stdin.py";
    std::ofstream(spec.worker_script) << "import time; time.sleep(15)\n";
    spec.timeout = std::chrono::milliseconds(250);
    auto request = request_with_input();
    request.inputs.begin()->second.payload =
        bytes(nlohmann::json({{"large", std::string(128 * 1024, 'x')}}).dump());
    const auto started = std::chrono::steady_clock::now();
    const auto result = python::PythonProcess{}.run(spec, request);
    CHECK(result.timed_out);
    CHECK(result.status.code() == ErrorCode::kTimeout);
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(3));
}

TEST_CASE("Python cancellation interrupts a blocked input pipe", "[python][unit][process-tree]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    spec.worker_script = temp.root / "ignore_stdin.py";
    std::ofstream(spec.worker_script) << "import time; time.sleep(15)\n";
    spec.timeout = std::chrono::seconds(10);
    auto request = request_with_input();
    request.inputs.begin()->second.payload =
        bytes(nlohmann::json({{"large", std::string(128 * 1024, 'x')}}).dump());
    concurrency::CancellationTokenSource cancelled;
    request.cancellation = cancelled.token();
    std::jthread trigger([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        cancelled.cancel();
    });
    const auto started = std::chrono::steady_clock::now();
    const auto result = python::PythonProcess{}.run(spec, request);
    CHECK(result.status.code() == ErrorCode::kCancelled);
    CHECK_FALSE(result.timed_out);
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(3));
}

TEST_CASE("Python workers share cancellable admission with pooled workers",
          "[python][unit][worker-budget]") {
    TempDir temp;
    auto spec = success_spec(temp.root);
    auto budget = std::make_shared<process::ProcessWorkerBudget>(1);
    auto reserved =
        budget->acquire(budget.get(), std::chrono::steady_clock::now() + std::chrono::seconds(1));
    REQUIRE(reserved.ok());
    auto held = std::move(reserved).value();
    auto request = request_with_input();
    request.worker_budget = budget;
    request.budget_owner = &request;
    concurrency::CancellationTokenSource cancelled;
    request.cancellation = cancelled.token();
    auto waiting =
        std::async(std::launch::async, [&] { return python::PythonProcess{}.run(spec, request); });
    CHECK(waiting.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout);
    cancelled.cancel();
    CHECK(waiting.get().status.code() == ErrorCode::kCancelled);
    held = process::ProcessWorkerPermit{};
    request.cancellation = concurrency::CancellationToken{};
    CHECK(python::PythonProcess{}.run(spec, request).ok());
    CHECK(budget->stats().active_workers == 0);
    CHECK(budget->stats().peak_workers == 1);
}

TEST_CASE("PythonWorkerBridge: multiport activation isolates inputs and stages all outputs",
          "[python][domain][runtime]") {
    TempDir temp;
    auto spec = success_spec(temp.root, {"multi-contract"});
    SECTION("all declared outputs commit together") {
        CHECK(spec.arguments.front() == "multi-contract");
    }
    SECTION("invalid second output discards the first output") {
        spec.arguments = {"multi-contract-invalid"};
    }
    python::PythonWorkerOptions options;
    options.specs_by_node_id["model"] = spec;
    runtime::NodeExecutorRegistry registry;
    REQUIRE(python::install_python_worker_node_executor(registry, options).ok());
    auto node = single_python_plan("domain", "model", spec.cache_identity).nodes.front();
    node.plugin_id = "independent.provider";
    node.inputs = {plan_input_pin("background"), plan_input_pin("target")};
    node.outputs = {plan_input_pin("first"), plan_input_pin("second")};
    runtime::RunContext context("domain-run", "domain");
    for (const auto& pin : node.inputs) {
        const auto value = pin.pin_id == "background" ? R"({"value":1})" : R"({"value":2})";
        context.put_data(node.node_id, pin.pin_id, pin.schema_id, pin.type_id, bytes(value));
    }
    context.set_fixed_node_payload(node.node_id, bytes(R"({"step":3})"));
    const auto* execute = registry.find_executor(node.manifest_node_id);
    REQUIRE(execute != nullptr);
    if (spec.arguments.front() == "multi-contract-invalid") {
        CHECK_THROWS((*execute)(node, context));
        for (const auto& pin : node.outputs)
            CHECK_FALSE(context.has_data(node.node_id, pin.pin_id, pin.schema_id, pin.type_id));
    } else {
        (*execute)(node, context);
        const auto& pin = node.outputs.front();
        const auto result = nlohmann::json::parse(
            text(context.get_data(node.node_id, pin.pin_id, pin.schema_id, pin.type_id)));
        CHECK(result.at("inputs").at("background").at("value") == 1);
        CHECK(result.at("inputs").at("target").at("value") == 2);
        CHECK(result.at("parameters").at("step") == 3);
        CHECK(result.at("resources").at("threads") == 1);
        CHECK_FALSE(std::filesystem::exists(result.at("cwd").get<std::string>()));
    }
    CHECK(std::filesystem::is_empty(temp.root));
}

TEST_CASE("Python worker parameter objects own their data and reject mixed DTO fields",
          "[python][structured]") {
    python::PythonWorkerRequest request;
    request.request_id = "run";
    request.node_id = "node";
    nlohmann::json parameters = {{"literal", "{not a JSON object}"}};
    request.parameters = parameters;
    parameters["literal"] = "edited";
    auto encoded = python::python_worker_request_to_json(request);
    REQUIRE(encoded.ok());
    auto decoded = python::python_worker_request_from_json(encoded.value());
    REQUIRE(decoded.ok());
    REQUIRE(decoded.value().parameters->at("literal") == "{not a JSON object}");
    request.parameters_json = "{}";
    REQUIRE_FALSE(python::python_worker_request_to_json(request).ok());
    REQUIRE_FALSE(
        python::python_worker_request_from_json(R"({"kind":"run","kind":"result"})").ok());
}
