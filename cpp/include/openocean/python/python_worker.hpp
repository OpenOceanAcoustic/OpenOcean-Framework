#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
#include "openocean/compiler/execution_plan.hpp"
#include "openocean/concurrency/cancellation_token.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/plugin/manifest.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/runtime/runtime_addresses.hpp"
#include "openocean/schema/schema.hpp"
#include "openocean/types/type_registry.hpp"

namespace openocean::python {

using DataPayload = runtime::RunContext::DataPayload;

inline constexpr std::string_view kPythonProtocolVersion = "openocean.python_worker.v1";
inline constexpr std::string_view kPythonPluginId = "openocean.python";
inline constexpr std::string_view kPythonExternalNodeId = "Python.External";
inline constexpr std::string_view kPythonJsonSchemaId = "PythonJson";
inline constexpr std::string_view kPythonWorkerSpecSchemaId = "PythonWorkerSpec";
inline constexpr std::string_view kPythonJsonTypeId = "python.json";
inline constexpr std::string_view kPythonInputPinId = "input";
inline constexpr std::string_view kPythonOutputPinId = "output";
inline constexpr std::string_view kPythonPipeTransport = "stdio_pipe";
inline constexpr std::string_view kPythonPipeRequestStream = "stdin";
inline constexpr std::string_view kPythonPipeResponseStream = "stdout";
inline constexpr std::string_view kPythonPipeErrorStream = "stderr";
inline constexpr std::string_view kPythonPipeFraming = "ndjson_line";
inline constexpr std::string_view kPythonPipeEncoding = "utf8_json";
inline constexpr std::string_view kPythonPipeStderrPolicy = "diagnostic_log_only";

struct PythonPipeContract {
    std::string transport = std::string(kPythonPipeTransport);
    std::string request_stream = std::string(kPythonPipeRequestStream);
    std::string response_stream = std::string(kPythonPipeResponseStream);
    std::string error_stream = std::string(kPythonPipeErrorStream);
    std::string framing = std::string(kPythonPipeFraming);
    std::string encoding = std::string(kPythonPipeEncoding);
    std::string stderr_policy = std::string(kPythonPipeStderrPolicy);
    std::string protocol_version = std::string(kPythonProtocolVersion);
    std::size_t max_message_bytes = 1024U * 1024U;
};

struct PythonDataRef {
    std::string schema_id;
    std::string type_id;
    std::uint32_t contract_version = 1;
    std::string encoding = "json";
    DataPayload payload;
    std::filesystem::path path;
    std::string dtype;
    std::vector<std::uint64_t> shape;
    std::string sha256;
};

struct PythonEnvironmentSpec {
    std::string environment_id = "default";
    std::filesystem::path python_executable;
    std::unordered_map<std::string, std::string> environment;
    std::vector<std::filesystem::path> path_entries;
    std::vector<std::filesystem::path> python_path_entries;
};

struct PythonResolvedEnvironment {
    std::string environment_id;
    std::filesystem::path python_executable;
    std::unordered_map<std::string, std::string> environment;
    std::string fingerprint;
};

struct PythonWorkerSpec {
    std::filesystem::path python_executable;
    std::filesystem::path worker_script;
    std::vector<std::string> arguments;
    std::filesystem::path staging_root;
    std::vector<std::filesystem::path> allowed_artifact_roots;
    std::unordered_map<std::string, std::string> environment;
    PythonEnvironmentSpec environment_spec;
    PythonPipeContract pipe_contract;
    std::string protocol_version = std::string(kPythonProtocolVersion);
    std::string output_pin_id = std::string(kPythonOutputPinId);
    std::string cache_identity;
    std::chrono::milliseconds timeout{30000};
    std::size_t max_stdout_bytes = 1024U * 1024U;
    std::size_t max_stderr_bytes = 64U * 1024U;
    std::size_t max_message_bytes = 1024U * 1024U;
    bool allow_path_traversal = false;
};

// Host-issued cooperative solver allowance, separate from shared Artifact bytes.
// It bounds compliant domain runtimes; it is not an OS memory sandbox.
struct PythonResourceGrant {
    std::uint32_t threads = 1;
    std::uint64_t memory_bytes = 256U * 1024U * 1024U;
    std::uint64_t max_output_bytes = 1024U * 1024U;
    std::uint64_t timeout_millis = 30000;
};

struct PythonWorkerRequest {
    std::shared_ptr<process::ProcessWorkerBudget> worker_budget;
    const void* budget_owner = nullptr;
    // In-memory control only; never serialized or included in cache identity.
    concurrency::CancellationToken cancellation;
    std::string protocol = std::string(kPythonProtocolVersion);
    std::string kind = "run";
    std::string request_id;
    std::string node_id;
    std::string manifest_node_id = std::string(kPythonExternalNodeId);
    std::string adapter_id;
    std::unordered_map<std::string, PythonDataRef> inputs;
    std::optional<PythonResourceGrant> resources;
    std::string parameters_json;  // Legacy text DTO, mutually exclusive with parameters.
    std::unordered_map<std::string, PythonDataRef> output_contracts;
    std::vector<std::string> artifact_roots;
    std::string artifact_output_root;
    std::vector<std::string> capabilities;
    std::optional<nlohmann::json> parameters;
};

struct PythonWorkerResponse {
    std::string protocol = std::string(kPythonProtocolVersion);
    std::string kind = "result";
    std::string request_id;
    bool ok = false;
    std::unordered_map<std::string, PythonDataRef> outputs;
    std::vector<diagnostics::Diagnostic> diagnostics;
};

struct PythonProcessResult {
    Status status = Status::Ok();
    int exit_code = -1;
    bool timed_out = false;
    bool stdout_truncated = false;
    bool stderr_truncated = false;
    std::string stdout_text;
    std::string stderr_text;
    PythonWorkerResponse response;

    [[nodiscard]] bool ok() const noexcept { return status.ok(); }
};

class PythonProcess {
public:
    [[nodiscard]] PythonProcessResult run(const PythonWorkerSpec& spec,
                                          const PythonWorkerRequest& request) const;
};

class PythonEnvResolver {
public:
    [[nodiscard]] Result<PythonResolvedEnvironment> resolve(
        const PythonEnvironmentSpec& spec) const;
    [[nodiscard]] Result<PythonResolvedEnvironment> resolve_worker_environment(
        const PythonWorkerSpec& spec) const;
};

struct PythonWorkerOptions {
    std::shared_ptr<process::ProcessWorkerBudget> worker_budget;
    const void* budget_owner = nullptr;
    std::unordered_map<std::string, PythonWorkerSpec> specs_by_node_id;
    std::unordered_map<std::string, PythonWorkerSpec> specs_by_manifest_node_id;
    std::unordered_map<runtime::ExecutorKey, PythonWorkerSpec> specs_by_executor_key;
    std::unordered_map<std::string, DataPayload> default_inputs_by_node_id;
    DataPayload default_input_payload = DataPayload{'{', '}'};
    std::string default_manifest_node_id = std::string(kPythonExternalNodeId);
    bool require_cache_identity = true;
};

[[nodiscard]] Status validate_python_pipe_contract(const PythonPipeContract& contract);
[[nodiscard]] Status validate_python_environment_spec(const PythonEnvironmentSpec& spec);
[[nodiscard]] Status validate_python_worker_spec(const PythonWorkerSpec& spec);
[[nodiscard]] Status validate_python_data_ref(const PythonDataRef& ref,
                                              const PythonWorkerSpec& spec,
                                              std::string_view field_path);
[[nodiscard]] Result<std::string> python_worker_effective_cache_identity(
    const PythonWorkerSpec& spec);

[[nodiscard]] std::string python_pipe_contract_to_json(const PythonPipeContract& contract);
[[nodiscard]] Result<PythonPipeContract> python_pipe_contract_from_json(std::string_view json_text);
[[nodiscard]] std::string python_worker_spec_to_json(const PythonWorkerSpec& spec);
[[nodiscard]] Result<PythonWorkerSpec> python_worker_spec_from_json(std::string_view json_text);
[[nodiscard]] Result<std::string> python_worker_request_to_json(const PythonWorkerRequest& request);
[[nodiscard]] Result<PythonWorkerRequest> python_worker_request_from_json(
    std::string_view json_text);
[[nodiscard]] Result<std::string> python_worker_response_to_json(
    const PythonWorkerResponse& response);
[[nodiscard]] Result<PythonWorkerResponse> python_worker_response_from_json(
    std::string_view json_text);

[[nodiscard]] plugin::PluginManifest python_plugin_manifest();
[[nodiscard]] std::vector<schema::Schema> python_schemas();
[[nodiscard]] std::vector<types::PinType> python_pin_types();
[[nodiscard]] types::TypeRegistry python_type_registry();

void to_json(nlohmann::json& j, const PythonWorkerSpec& spec);
void from_json(const nlohmann::json& j, PythonWorkerSpec& spec);
void to_json(nlohmann::json& j, const PythonEnvironmentSpec& spec);
void from_json(const nlohmann::json& j, PythonEnvironmentSpec& spec);
void to_json(nlohmann::json& j, const PythonPipeContract& contract);
void from_json(const nlohmann::json& j, PythonPipeContract& contract);

[[nodiscard]] Status install_python_worker_node_executor(runtime::NodeExecutorRegistry& registry,
                                                         PythonWorkerOptions options);

}  // namespace openocean::python
