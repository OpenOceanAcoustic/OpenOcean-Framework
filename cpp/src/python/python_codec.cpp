#include "python_codec.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "openocean/diagnostics/severity.hpp"
#include "openocean/io/json.hpp"
#include "openocean/python/python_worker.hpp"
#include "python_environment.hpp"
#include "python_support.hpp"
namespace openocean::python {
namespace detail {
constexpr std::chrono::milliseconds kMaxTimeout{24LL * 60LL * 60LL * 1000LL};
[[nodiscard]] diagnostics::Severity severity_from_string(std::string_view text) noexcept {
    if (text == "debug") return diagnostics::Severity::kDebug;
    if (text == "info") return diagnostics::Severity::kInfo;
    if (text == "warning") return diagnostics::Severity::kWarning;
    if (text == "fatal") return diagnostics::Severity::kFatal;
    return diagnostics::Severity::kError;
}

[[nodiscard]] nlohmann::json diagnostic_to_json(const diagnostics::Diagnostic& diagnostic) {
    return nlohmann::json{
        {"severity", std::string(diagnostics::to_string(diagnostic.severity))},
        {"code", diagnostic.code},
        {"message", diagnostic.message},
        {"run_id", diagnostic.run_id},
        {"node_id", diagnostic.node_id},
        {"pin_id", diagnostic.pin_id},
        {"field_path", diagnostic.field_path},
        {"suggestion", diagnostic.suggestion},
        {"asset_id", diagnostic.asset_id},
        {"call_site_path", diagnostic.call_site_path},
    };
}

[[nodiscard]] diagnostics::Diagnostic diagnostic_from_json(const nlohmann::json& j) {
    diagnostics::Diagnostic diagnostic;
    diagnostic.severity = severity_from_string(j.value("severity", "error"));
    diagnostic.code = j.value("code", "");
    diagnostic.message = j.value("message", "");
    diagnostic.run_id = j.value("run_id", "");
    diagnostic.node_id = j.value("node_id", "");
    diagnostic.pin_id = j.value("pin_id", "");
    diagnostic.field_path = j.value("field_path", "");
    diagnostic.suggestion = j.value("suggestion", "");
    diagnostic.asset_id = j.value("asset_id", "");
    diagnostic.call_site_path = j.value("call_site_path", "");
    return diagnostic;
}

[[nodiscard]] Result<nlohmann::json> data_ref_to_json_checked(const PythonDataRef& ref,
                                                              std::string_view field_path) {
    nlohmann::json j{
        {"schema_id", ref.schema_id},
        {"type_id", ref.type_id},
        {"contract_version", ref.contract_version},
        {"encoding", ref.encoding},
    };
    if (ref.encoding == "json") {
        const auto text = payload_to_string(ref.payload);
        auto parsed = io::parse_json(text);
        if (!parsed.ok()) {
            return Result<nlohmann::json>::Error(python_error(
                ErrorCode::kJsonSyntax, "PythonDataRef JSON payload is malformed",
                owned(field_path) + ".payload", "Provide a UTF-8 JSON payload for encoding=json."));
        }
        j["payload"] = std::move(parsed).value();
    } else {
        j["path"] = ref.path.string();
        j["dtype"] = ref.dtype;
        j["shape"] = ref.shape;
        if (!ref.sha256.empty()) j["sha256"] = ref.sha256;
    }
    return Result<nlohmann::json>::Ok(std::move(j));
}

[[nodiscard]] Result<PythonDataRef> data_ref_from_json_checked(const nlohmann::json& j,
                                                               std::string_view field_path) {
    if (!j.is_object()) {
        return Result<PythonDataRef>::Error(python_error(
            ErrorCode::kTypeMismatch, "PythonDataRef must be a JSON object", owned(field_path),
            "Use an object with schema_id, type_id, contract_version, encoding, and "
            "payload/path."));
    }

    PythonDataRef ref;
    try {
        ref.schema_id = j.value("schema_id", "");
        ref.type_id = j.value("type_id", "");
        ref.contract_version = j.value("contract_version", 0U);
        ref.encoding = j.value("encoding", "json");
        if (ref.encoding == "json") {
            if (!j.contains("payload")) {
                return Result<PythonDataRef>::Error(python_error(
                    ErrorCode::kFieldMissing, "PythonDataRef JSON payload is missing",
                    owned(field_path) + ".payload", "Provide payload for encoding=json."));
            }
            ref.payload = string_to_payload(j.at("payload").dump());
        } else {
            ref.path = std::filesystem::path(j.value("path", ""));
            ref.dtype = j.value("dtype", "");
            ref.shape = j.value("shape", std::vector<std::uint64_t>{});
            ref.sha256 = j.value("sha256", "");
        }
    } catch (const std::exception& e) {
        return Result<PythonDataRef>::Error(python_error(
            ErrorCode::kParseError, std::string("PythonDataRef cannot be decoded: ") + e.what(),
            owned(field_path), "Check PythonDataRef field types."));
    }
    return Result<PythonDataRef>::Ok(std::move(ref));
}

[[nodiscard]] Status validate_protocol(std::string_view protocol, std::string_view field_path) {
    if (protocol != kPythonProtocolVersion) {
        return python_error(ErrorCode::kPluginVersionMismatch,
                            "unsupported Python Worker protocol version", owned(field_path),
                            "Use protocol " + owned(kPythonProtocolVersion) + ".");
    }
    return Status::Ok();
}

[[nodiscard]] PythonPipeContract effective_pipe_contract(const PythonWorkerSpec& spec) {
    auto contract = spec.pipe_contract;
    contract.protocol_version = spec.protocol_version;
    contract.max_message_bytes = spec.max_message_bytes;
    return contract;
}

[[nodiscard]] Status validate_data_ref_basic(const PythonDataRef& ref,
                                             std::string_view field_path) {
    if (ref.schema_id.empty()) {
        return python_error(ErrorCode::kInvalidArgument, "PythonDataRef schema_id is empty",
                            owned(field_path) + ".schema_id",
                            "Bind every worker payload to a schema contract.");
    }
    if (ref.type_id.empty()) {
        return python_error(ErrorCode::kInvalidArgument, "PythonDataRef type_id is empty",
                            owned(field_path) + ".type_id",
                            "Bind every worker payload to a canonical PinType.");
    }
    if (ref.contract_version == 0U) {
        return python_error(ErrorCode::kInvalidArgument,
                            "PythonDataRef contract_version must be greater than zero",
                            owned(field_path) + ".contract_version",
                            "Use the schema contract version declared by the graph compiler.");
    }
    if (ref.encoding.empty()) {
        return python_error(
            ErrorCode::kInvalidArgument, "PythonDataRef encoding is empty",
            owned(field_path) + ".encoding",
            "Use encoding=json for inline payloads or an explicit artifact encoding.");
    }
    if (contains_nul(ref.schema_id) || contains_nul(ref.type_id) || contains_nul(ref.encoding) ||
        contains_nul(ref.dtype) || contains_nul(ref.sha256)) {
        return python_error(ErrorCode::kInvalidArgument, "PythonDataRef contains a NUL byte",
                            owned(field_path), "Remove embedded NUL bytes from protocol fields.");
    }
    if (ref.encoding == "json" && !parse_json_payload(ref.payload)) {
        return python_error(ErrorCode::kJsonSyntax, "PythonDataRef payload is not valid JSON",
                            owned(field_path) + ".payload",
                            "Provide a UTF-8 JSON value for encoding=json.");
    }
    if (ref.encoding != "json" && ref.encoding != "npy_file" && ref.encoding != "file_ref") {
        return python_error(ErrorCode::kInvalidArgument, "PythonDataRef encoding is unsupported",
                            owned(field_path) + ".encoding",
                            "Use json, npy_file, or file_ref in the M09 worker bridge.");
    }
    return Status::Ok();
}

}  // namespace detail
using namespace detail;
Status validate_python_pipe_contract(const PythonPipeContract& contract) {
    const auto check = [&](std::string_view actual, std::string_view expected,
                           std::string field_path, const std::string& label) -> Status {
        if (actual != expected) {
            return python_error(
                ErrorCode::kInvalidArgument, "Python pipe contract " + label + " is unsupported",
                std::move(field_path),
                "Use " + owned(expected) + " for the M09 stdio pipe worker contract.");
        }
        return Status::Ok();
    };

    if (contains_nul(contract.transport) || contains_nul(contract.request_stream) ||
        contains_nul(contract.response_stream) || contains_nul(contract.error_stream) ||
        contains_nul(contract.framing) || contains_nul(contract.encoding) ||
        contains_nul(contract.stderr_policy) || contains_nul(contract.protocol_version)) {
        return python_error(ErrorCode::kInvalidArgument, "Python pipe contract contains a NUL byte",
                            "pipe_contract",
                            "Remove embedded NUL bytes from pipe contract fields.");
    }
    auto status =
        check(contract.transport, kPythonPipeTransport, "pipe_contract.transport", "transport");
    if (!status.ok()) return status;
    status = check(contract.request_stream, kPythonPipeRequestStream,
                   "pipe_contract.request_stream", "request_stream");
    if (!status.ok()) return status;
    status = check(contract.response_stream, kPythonPipeResponseStream,
                   "pipe_contract.response_stream", "response_stream");
    if (!status.ok()) return status;
    status = check(contract.error_stream, kPythonPipeErrorStream, "pipe_contract.error_stream",
                   "error_stream");
    if (!status.ok()) return status;
    status = check(contract.framing, kPythonPipeFraming, "pipe_contract.framing", "framing");
    if (!status.ok()) return status;
    status = check(contract.encoding, kPythonPipeEncoding, "pipe_contract.encoding", "encoding");
    if (!status.ok()) return status;
    status = check(contract.stderr_policy, kPythonPipeStderrPolicy, "pipe_contract.stderr_policy",
                   "stderr_policy");
    if (!status.ok()) return status;
    status = validate_protocol(contract.protocol_version, "pipe_contract.protocol_version");
    if (!status.ok()) return status;
    if (contract.max_message_bytes == 0U) {
        return python_error(
            ErrorCode::kInvalidArgument, "Python pipe contract max_message_bytes must be positive",
            "pipe_contract.max_message_bytes", "Set a positive protocol message byte limit.");
    }
    return Status::Ok();
}

void to_json(nlohmann::json& j, const PythonPipeContract& contract) {
    j = nlohmann::json{
        {"transport", contract.transport},
        {"request_stream", contract.request_stream},
        {"response_stream", contract.response_stream},
        {"error_stream", contract.error_stream},
        {"framing", contract.framing},
        {"encoding", contract.encoding},
        {"stderr_policy", contract.stderr_policy},
        {"protocol_version", contract.protocol_version},
        {"max_message_bytes", contract.max_message_bytes},
    };
}

void from_json(const nlohmann::json& j, PythonPipeContract& contract) {
    contract.transport = j.value("transport", owned(kPythonPipeTransport));
    contract.request_stream = j.value("request_stream", owned(kPythonPipeRequestStream));
    contract.response_stream = j.value("response_stream", owned(kPythonPipeResponseStream));
    contract.error_stream = j.value("error_stream", owned(kPythonPipeErrorStream));
    contract.framing = j.value("framing", owned(kPythonPipeFraming));
    contract.encoding = j.value("encoding", owned(kPythonPipeEncoding));
    contract.stderr_policy = j.value("stderr_policy", owned(kPythonPipeStderrPolicy));
    contract.protocol_version = j.value("protocol_version", owned(kPythonProtocolVersion));
    contract.max_message_bytes =
        j.value("max_message_bytes", static_cast<std::size_t>(std::size_t{1024U} * 1024U));
}

std::string python_pipe_contract_to_json(const PythonPipeContract& contract) {
    nlohmann::json j = contract;
    return j.dump();
}

Result<PythonPipeContract> python_pipe_contract_from_json(std::string_view json_text) {
    auto decoded = io::parse_json(json_text);
    if (!decoded.ok()) return Result<PythonPipeContract>::Error(decoded.status());
    const auto& parsed = decoded.value();
    if (!parsed.is_object()) {
        return Result<PythonPipeContract>::Error(
            python_error(ErrorCode::kJsonSyntax, "PythonPipeContract JSON is malformed",
                         "pipe_contract", "Provide a valid JSON object for PythonPipeContract."));
    }
    try {
        auto contract = parsed.get<PythonPipeContract>();
        auto status = validate_python_pipe_contract(contract);
        if (!status.ok()) return Result<PythonPipeContract>::Error(std::move(status));
        return Result<PythonPipeContract>::Ok(std::move(contract));
    } catch (const std::exception& e) {
        return Result<PythonPipeContract>::Error(
            python_error(ErrorCode::kParseError,
                         std::string("PythonPipeContract JSON cannot be decoded: ") + e.what(),
                         "pipe_contract", "Check PythonPipeContract field types."));
    }
}

Status validate_python_data_ref(const PythonDataRef& ref, const PythonWorkerSpec& spec,
                                std::string_view field_path) {
    auto status = validate_data_ref_basic(ref, field_path);
    if (!status.ok()) return status;
    if (ref.encoding == "json") return Status::Ok();

    if (ref.path.empty()) {
        return python_error(ErrorCode::kInvalidArgument, "Python artifact path is empty",
                            owned(field_path) + ".path",
                            "Provide a file path for artifact-backed DataRef values.");
    }
    if (path_has_nul(ref.path)) {
        return python_error(ErrorCode::kInvalidArgument, "Python artifact path contains a NUL byte",
                            owned(field_path) + ".path",
                            "Remove embedded NUL bytes from artifact paths.");
    }
    if (ref.dtype.empty()) {
        return python_error(ErrorCode::kInvalidArgument, "Python artifact dtype is empty",
                            owned(field_path) + ".dtype",
                            "Carry dtype metadata for file-backed scientific arrays.");
    }
    if (ref.shape.empty()) {
        return python_error(ErrorCode::kInvalidArgument, "Python artifact shape is empty",
                            owned(field_path) + ".shape",
                            "Carry shape metadata for file-backed scientific arrays.");
    }
    if (!spec.allow_path_traversal && (ref.path.is_absolute() || path_has_parent_ref(ref.path))) {
        return python_error(
            ErrorCode::kInvalidArgument, "Python artifact path escapes the staging directory",
            owned(field_path) + ".path",
            "Use a relative artifact path or explicitly allow traversal for trusted tests.");
    }

    auto candidate = ref.path.is_absolute() ? ref.path : spec.staging_root / ref.path;
    std::vector<std::filesystem::path> roots = spec.allowed_artifact_roots;
    if (!spec.staging_root.empty()) roots.push_back(spec.staging_root);
    if (!spec.allow_path_traversal && roots.empty()) {
        return python_error(ErrorCode::kInvalidArgument, "Python artifact roots are not configured",
                            "allowed_artifact_roots",
                            "Set staging_root or allowed_artifact_roots before accepting "
                            "file-backed DataRef values.");
    }
    if (!roots.empty()) {
        const bool allowed = std::any_of(roots.begin(), roots.end(), [&](const auto& root) {
            return path_inside_root(candidate, root);
        });
        if (!allowed) {
            return python_error(
                ErrorCode::kInvalidArgument, "Python artifact path is outside allowed roots",
                owned(field_path) + ".path",
                "Place artifacts under staging_root or an allowed_artifact_roots entry.");
        }
    }

    std::error_code ec;
    if (!std::filesystem::exists(candidate, ec) ||
        !std::filesystem::is_regular_file(candidate, ec)) {
        return python_error(ErrorCode::kFileNotFound, "Python artifact file does not exist",
                            owned(field_path) + ".path",
                            "Write the artifact file before returning its DataRef descriptor.");
    }
    return Status::Ok();
}

void to_json(nlohmann::json& j, const PythonEnvironmentSpec& spec) {
    std::vector<std::string> path_entries;
    path_entries.reserve(spec.path_entries.size());
    for (const auto& path : spec.path_entries) path_entries.push_back(path.string());

    std::vector<std::string> python_path_entries;
    python_path_entries.reserve(spec.python_path_entries.size());
    for (const auto& path : spec.python_path_entries) {
        python_path_entries.push_back(path.string());
    }

    j = nlohmann::json{
        {"environment_id", spec.environment_id},
        {"python_executable", spec.python_executable.string()},
        {"environment", spec.environment},
        {"path_entries", path_entries},
        {"python_path_entries", python_path_entries},
    };
}

void from_json(const nlohmann::json& j, PythonEnvironmentSpec& spec) {
    spec.environment_id = j.value("environment_id", "default");
    spec.python_executable = std::filesystem::path(j.value("python_executable", ""));
    spec.environment = j.value("environment", std::unordered_map<std::string, std::string>{});
    spec.path_entries.clear();
    for (const auto& path : j.value("path_entries", std::vector<std::string>{})) {
        spec.path_entries.emplace_back(path);
    }
    spec.python_path_entries.clear();
    for (const auto& path : j.value("python_path_entries", std::vector<std::string>{})) {
        spec.python_path_entries.emplace_back(path);
    }
}

void to_json(nlohmann::json& j, const PythonWorkerSpec& spec) {
    std::vector<std::string> artifact_roots;
    artifact_roots.reserve(spec.allowed_artifact_roots.size());
    for (const auto& root : spec.allowed_artifact_roots) artifact_roots.push_back(root.string());

    j = nlohmann::json{
        {"python_executable", spec.python_executable.string()},
        {"worker_script", spec.worker_script.string()},
        {"arguments", spec.arguments},
        {"staging_root", spec.staging_root.string()},
        {"allowed_artifact_roots", artifact_roots},
        {"environment", spec.environment},
        {"environment_spec", effective_environment_spec(spec)},
        {"pipe_contract", effective_pipe_contract(spec)},
        {"protocol_version", spec.protocol_version},
        {"output_pin_id", spec.output_pin_id},
        {"cache_identity", spec.cache_identity},
        {"timeout_millis", spec.timeout.count()},
        {"max_stdout_bytes", spec.max_stdout_bytes},
        {"max_stderr_bytes", spec.max_stderr_bytes},
        {"max_message_bytes", spec.max_message_bytes},
        {"allow_path_traversal", spec.allow_path_traversal},
    };
}

void from_json(const nlohmann::json& j, PythonWorkerSpec& spec) {
    spec.python_executable = std::filesystem::path(j.value("python_executable", ""));
    spec.worker_script = std::filesystem::path(j.value("worker_script", ""));
    spec.arguments = j.value("arguments", std::vector<std::string>{});
    spec.staging_root = std::filesystem::path(j.value("staging_root", ""));
    spec.allowed_artifact_roots.clear();
    for (const auto& root : j.value("allowed_artifact_roots", std::vector<std::string>{})) {
        spec.allowed_artifact_roots.emplace_back(root);
    }
    spec.environment = j.value("environment", std::unordered_map<std::string, std::string>{});
    spec.environment_spec = j.value("environment_spec", PythonEnvironmentSpec{});
    spec.pipe_contract = j.value("pipe_contract", PythonPipeContract{});
    spec.protocol_version = j.value("protocol_version", owned(kPythonProtocolVersion));
    spec.output_pin_id = j.value("output_pin_id", owned(kPythonOutputPinId));
    spec.cache_identity = j.value("cache_identity", "");
    spec.timeout = std::chrono::milliseconds(j.value("timeout_millis", 30000LL));
    spec.max_stdout_bytes =
        j.value("max_stdout_bytes", static_cast<std::size_t>(std::size_t{1024U} * 1024U));
    spec.max_stderr_bytes =
        j.value("max_stderr_bytes", static_cast<std::size_t>(std::size_t{64U} * 1024U));
    spec.max_message_bytes =
        j.value("max_message_bytes", static_cast<std::size_t>(std::size_t{1024U} * 1024U));
    spec.allow_path_traversal = j.value("allow_path_traversal", false);
    if (!j.contains("protocol_version") && j.contains("pipe_contract")) {
        spec.protocol_version = spec.pipe_contract.protocol_version;
    }
    if (!j.contains("max_message_bytes") && j.contains("pipe_contract")) {
        spec.max_message_bytes = spec.pipe_contract.max_message_bytes;
    }
    if (spec.python_executable.empty() && !spec.environment_spec.python_executable.empty()) {
        spec.python_executable = spec.environment_spec.python_executable;
    }
    spec.pipe_contract.protocol_version = spec.protocol_version;
    spec.pipe_contract.max_message_bytes = spec.max_message_bytes;
}

std::string python_worker_spec_to_json(const PythonWorkerSpec& spec) {
    nlohmann::json j = spec;
    return j.dump();
}

Result<PythonWorkerSpec> python_worker_spec_from_json(std::string_view json_text) {
    auto decoded = io::parse_json(json_text);
    if (!decoded.ok()) return Result<PythonWorkerSpec>::Error(decoded.status());
    const auto& parsed = decoded.value();
    if (!parsed.is_object()) {
        return Result<PythonWorkerSpec>::Error(python_error(
            ErrorCode::kJsonSyntax, "PythonWorkerSpec JSON is malformed", "python_worker_spec",
            "Provide a valid JSON object for PythonWorkerSpec."));
    }
    try {
        auto spec = parsed.get<PythonWorkerSpec>();
        auto status = validate_python_worker_spec(spec);
        if (!status.ok()) return Result<PythonWorkerSpec>::Error(std::move(status));
        return Result<PythonWorkerSpec>::Ok(std::move(spec));
    } catch (const std::exception& e) {
        return Result<PythonWorkerSpec>::Error(
            python_error(ErrorCode::kParseError,
                         std::string("PythonWorkerSpec JSON cannot be decoded: ") + e.what(),
                         "python_worker_spec", "Check PythonWorkerSpec field types."));
    }
}

Result<std::string> python_worker_request_to_json(const PythonWorkerRequest& request) {
    auto status = validate_protocol(request.protocol, "protocol");
    if (!status.ok()) return Result<std::string>::Error(std::move(status));
    if (request.kind != "run") {
        return Result<std::string>::Error(
            python_error(ErrorCode::kInvalidArgument, "PythonWorkerRequest kind must be run",
                         "kind", "Use kind=run for worker execution requests."));
    }
    if (request.request_id.empty() || request.node_id.empty()) {
        return Result<std::string>::Error(
            python_error(ErrorCode::kInvalidArgument, "PythonWorkerRequest missing required ids",
                         "request_id", "Provide request_id and node_id."));
    }

    nlohmann::json inputs = nlohmann::json::object();
    for (const auto& [pin_id, ref] : request.inputs) {
        auto ref_status = validate_data_ref_basic(ref, "inputs." + pin_id);
        if (!ref_status.ok()) return Result<std::string>::Error(std::move(ref_status));
        auto encoded = data_ref_to_json_checked(ref, "inputs." + pin_id);
        if (encoded.is_error()) return Result<std::string>::Error(encoded.status());
        inputs[pin_id] = std::move(encoded).value();
    }

    nlohmann::json j{
        {"protocol", request.protocol},
        {"kind", request.kind},
        {"request_id", request.request_id},
        {"node_id", request.node_id},
        {"manifest_node_id", request.manifest_node_id},
        {"adapter_id", request.adapter_id},
        {"inputs", std::move(inputs)},
    };
    if (request.parameters && !request.parameters_json.empty())
        return Result<std::string>::Error(ErrorCode::kInvalidArgument,
                                          "parameters and parameters_json are mutually exclusive");
    nlohmann::json parameters = nlohmann::json::object();
    if (request.parameters)
        parameters = *request.parameters;
    else if (!request.parameters_json.empty()) {
        auto decoded = io::parse_json(request.parameters_json);
        if (!decoded.ok()) return Result<std::string>::Error(decoded.status());
        parameters = std::move(decoded).value();
    }
    auto parameters_status = io::validate_json(parameters);
    if (!parameters_status.ok()) return Result<std::string>::Error(parameters_status);
    if (!parameters.is_object()) {
        return Result<std::string>::Error(
            python_error(ErrorCode::kTypeMismatch, "Worker parameters must be an object",
                         "parameters", "Pass the immutable prepared node parameter object."));
    }
    j["parameters"] = parameters;
    j["artifact_roots"] = request.artifact_roots;
    j["artifact_output_root"] = request.artifact_output_root;
    j["capabilities"] = request.capabilities;
    j["output_contracts"] = nlohmann::json::object();
    for (const auto& [pin_id, ref] : request.output_contracts) {
        j["output_contracts"][pin_id] = {{"schema_id", ref.schema_id},
                                         {"type_id", ref.type_id},
                                         {"contract_version", ref.contract_version}};
    }
    if (request.resources) {
        const auto& grant = *request.resources;
        if (grant.threads != 1U || grant.memory_bytes == 0U ||
            grant.memory_bytes > 256U * 1024U * 1024U || grant.max_output_bytes == 0U ||
            grant.timeout_millis == 0U || grant.timeout_millis > 86400000U) {
            return Result<std::string>::Error(
                python_error(ErrorCode::kInvalidArgument, "Python worker resource grant is invalid",
                             "resources", "Use a finite host-issued solver allowance."));
        }
        j["resources"] = {{"threads", grant.threads},
                          {"memory_bytes", grant.memory_bytes},
                          {"max_output_bytes", grant.max_output_bytes},
                          {"timeout_millis", grant.timeout_millis}};
    }
    return Result<std::string>::Ok(j.dump());
}

Result<PythonWorkerRequest> python_worker_request_from_json(std::string_view json_text) {
    auto decoded = io::parse_json(json_text);
    if (!decoded.ok()) return Result<PythonWorkerRequest>::Error(decoded.status());
    const auto& parsed = decoded.value();
    if (!parsed.is_object()) {
        return Result<PythonWorkerRequest>::Error(
            python_error(ErrorCode::kJsonSyntax, "PythonWorkerRequest JSON is malformed",
                         "python_worker_request", "Provide one NDJSON request object per line."));
    }
    if (!parsed.is_object()) {
        return Result<PythonWorkerRequest>::Error(python_error(
            ErrorCode::kTypeMismatch, "PythonWorkerRequest must be a JSON object",
            "python_worker_request",
            "Provide an object with protocol, kind, request_id, node_id, and inputs."));
    }

    PythonWorkerRequest request;
    try {
        request.protocol = parsed.value("protocol", "");
        auto protocol = validate_protocol(request.protocol, "protocol");
        if (!protocol.ok()) return Result<PythonWorkerRequest>::Error(std::move(protocol));
        request.kind = parsed.value("kind", "");
        if (request.kind != "run") {
            return Result<PythonWorkerRequest>::Error(
                python_error(ErrorCode::kInvalidArgument, "PythonWorkerRequest kind must be run",
                             "kind", "Use kind=run for worker execution requests."));
        }
        request.request_id = parsed.value("request_id", "");
        request.node_id = parsed.value("node_id", "");
        request.manifest_node_id = parsed.value("manifest_node_id", "");
        request.adapter_id = parsed.value("adapter_id", "");
        request.artifact_roots = parsed.value("artifact_roots", std::vector<std::string>{});
        request.artifact_output_root = parsed.value("artifact_output_root", std::string{});
        request.capabilities = parsed.value("capabilities", std::vector<std::string>{});
        if (parsed.contains("parameters")) {
            if (!parsed.at("parameters").is_object()) {
                return Result<PythonWorkerRequest>::Error(python_error(
                    ErrorCode::kTypeMismatch, "Worker parameters must be an object", "parameters",
                    "Pass the immutable prepared node parameter object."));
            }
            request.parameters = parsed.at("parameters");
        }
        if (parsed.contains("output_contracts")) {
            if (!parsed.at("output_contracts").is_object()) {
                return Result<PythonWorkerRequest>::Error(
                    python_error(ErrorCode::kTypeMismatch, "Output contracts must be an object",
                                 "output_contracts", "Pass the compiled output contract map."));
            }
            for (const auto& [pin_id, value] : parsed.at("output_contracts").items()) {
                PythonDataRef ref;
                ref.schema_id = value.at("schema_id").get<std::string>();
                ref.type_id = value.at("type_id").get<std::string>();
                ref.contract_version = value.at("contract_version").get<std::uint32_t>();
                if (ref.schema_id.empty() || ref.type_id.empty() || ref.contract_version == 0U) {
                    return Result<PythonWorkerRequest>::Error(python_error(
                        ErrorCode::kInvalidArgument, "Output contract identity is incomplete",
                        "output_contracts", "Use the compiled output contracts."));
                }
                request.output_contracts.emplace(pin_id, std::move(ref));
            }
        }
        if (parsed.contains("resources")) {
            const auto& value = parsed.at("resources");
            for (const auto* key :
                 {"threads", "memory_bytes", "max_output_bytes", "timeout_millis"}) {
                if (!value.at(key).is_number_unsigned() ||
                    value.at(key).get<std::uint64_t>() == 0U) {
                    return Result<PythonWorkerRequest>::Error(
                        python_error(ErrorCode::kInvalidArgument,
                                     "Resource grant must contain positive integers", "resources",
                                     "Use the host-issued resource grant unchanged."));
                }
            }
            if (value.at("threads").get<std::uint64_t>() != 1U ||
                value.at("memory_bytes").get<std::uint64_t>() > 256U * 1024U * 1024U ||
                value.at("timeout_millis").get<std::uint64_t>() > 86400000U) {
                return Result<PythonWorkerRequest>::Error(
                    python_error(ErrorCode::kInvalidArgument, "Resource grant exceeds host limits",
                                 "resources", "Use the host-issued resource grant unchanged."));
            }
            request.resources =
                PythonResourceGrant{1U, value.at("memory_bytes").get<std::uint64_t>(),
                                    value.at("max_output_bytes").get<std::uint64_t>(),
                                    value.at("timeout_millis").get<std::uint64_t>()};
        }
        if (request.request_id.empty() || request.node_id.empty()) {
            return Result<PythonWorkerRequest>::Error(
                python_error(ErrorCode::kFieldMissing, "PythonWorkerRequest missing required ids",
                             "request_id", "Provide request_id and node_id."));
        }
        if (parsed.contains("inputs") && parsed.at("inputs").is_object()) {
            for (const auto& [pin_id, value] : parsed.at("inputs").items()) {
                auto ref = data_ref_from_json_checked(value, "inputs." + pin_id);
                if (ref.is_error()) return Result<PythonWorkerRequest>::Error(ref.status());
                auto ref_status = validate_data_ref_basic(ref.value(), "inputs." + pin_id);
                if (!ref_status.ok())
                    return Result<PythonWorkerRequest>::Error(std::move(ref_status));
                request.inputs.emplace(pin_id, std::move(ref).value());
            }
        }
    } catch (const std::exception& e) {
        return Result<PythonWorkerRequest>::Error(
            python_error(ErrorCode::kParseError,
                         std::string("PythonWorkerRequest JSON cannot be decoded: ") + e.what(),
                         "python_worker_request", "Check request field types."));
    }
    return Result<PythonWorkerRequest>::Ok(std::move(request));
}

Result<std::string> python_worker_response_to_json(const PythonWorkerResponse& response) {
    auto status = validate_protocol(response.protocol, "protocol");
    if (!status.ok()) return Result<std::string>::Error(std::move(status));
    if (response.kind != "result") {
        return Result<std::string>::Error(
            python_error(ErrorCode::kInvalidArgument, "PythonWorkerResponse kind must be result",
                         "kind", "Use kind=result for worker responses."));
    }
    if (response.request_id.empty()) {
        return Result<std::string>::Error(
            python_error(ErrorCode::kInvalidArgument, "PythonWorkerResponse request_id is empty",
                         "request_id", "Echo the request_id from the worker request."));
    }

    nlohmann::json outputs = nlohmann::json::object();
    for (const auto& [pin_id, ref] : response.outputs) {
        auto ref_status = validate_data_ref_basic(ref, "outputs." + pin_id);
        if (!ref_status.ok()) return Result<std::string>::Error(std::move(ref_status));
        auto encoded = data_ref_to_json_checked(ref, "outputs." + pin_id);
        if (encoded.is_error()) return Result<std::string>::Error(encoded.status());
        outputs[pin_id] = std::move(encoded).value();
    }

    nlohmann::json diagnostics = nlohmann::json::array();
    for (const auto& diagnostic : response.diagnostics) {
        diagnostics.push_back(diagnostic_to_json(diagnostic));
    }

    nlohmann::json j{
        {"protocol", response.protocol},     {"kind", response.kind},
        {"request_id", response.request_id}, {"ok", response.ok},
        {"outputs", std::move(outputs)},     {"diagnostics", std::move(diagnostics)},
    };
    return Result<std::string>::Ok(j.dump());
}

Result<PythonWorkerResponse> python_worker_response_from_json(std::string_view json_text) {
    auto decoded = io::parse_json(json_text);
    if (!decoded.ok()) return Result<PythonWorkerResponse>::Error(decoded.status());
    const auto& parsed = decoded.value();
    if (!parsed.is_object()) {
        return Result<PythonWorkerResponse>::Error(python_error(
            ErrorCode::kJsonSyntax, "PythonWorkerResponse JSON is malformed",
            "python_worker_response", "Worker must emit exactly one valid NDJSON response line."));
    }
    if (!parsed.is_object()) {
        return Result<PythonWorkerResponse>::Error(
            python_error(ErrorCode::kTypeMismatch, "PythonWorkerResponse must be a JSON object",
                         "python_worker_response",
                         "Provide an object with protocol, kind, request_id, ok, and outputs."));
    }

    PythonWorkerResponse response;
    try {
        response.protocol = parsed.value("protocol", "");
        auto protocol = validate_protocol(response.protocol, "protocol");
        if (!protocol.ok()) return Result<PythonWorkerResponse>::Error(std::move(protocol));
        response.kind = parsed.value("kind", "");
        if (response.kind != "result") {
            return Result<PythonWorkerResponse>::Error(python_error(
                ErrorCode::kInvalidArgument, "PythonWorkerResponse kind must be result", "kind",
                "Use kind=result for worker responses."));
        }
        response.request_id = parsed.value("request_id", "");
        response.ok = parsed.value("ok", false);
        if (response.request_id.empty()) {
            return Result<PythonWorkerResponse>::Error(
                python_error(ErrorCode::kFieldMissing, "PythonWorkerResponse request_id is empty",
                             "request_id", "Echo the request_id from the worker request."));
        }
        if (parsed.contains("outputs") && parsed.at("outputs").is_object()) {
            for (const auto& [pin_id, value] : parsed.at("outputs").items()) {
                auto ref = data_ref_from_json_checked(value, "outputs." + pin_id);
                if (ref.is_error()) return Result<PythonWorkerResponse>::Error(ref.status());
                auto ref_status = validate_data_ref_basic(ref.value(), "outputs." + pin_id);
                if (!ref_status.ok())
                    return Result<PythonWorkerResponse>::Error(std::move(ref_status));
                response.outputs.emplace(pin_id, std::move(ref).value());
            }
        }
        if (parsed.contains("diagnostics") && parsed.at("diagnostics").is_array()) {
            for (const auto& diagnostic : parsed.at("diagnostics")) {
                response.diagnostics.push_back(diagnostic_from_json(diagnostic));
            }
        }
    } catch (const std::exception& e) {
        return Result<PythonWorkerResponse>::Error(
            python_error(ErrorCode::kParseError,
                         std::string("PythonWorkerResponse JSON cannot be decoded: ") + e.what(),
                         "python_worker_response", "Check response field types."));
    }
    return Result<PythonWorkerResponse>::Ok(std::move(response));
}

}  // namespace openocean::python
