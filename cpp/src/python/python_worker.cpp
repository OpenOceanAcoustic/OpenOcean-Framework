#include "openocean/python/python_worker.hpp"
#include "openocean/process/process_lifecycle.hpp"

#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/diagnostics/severity.hpp"
#include "openocean/hashing/hash_builder.hpp"

#include <nlohmann/json.hpp>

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
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace openocean::python {

namespace {

constexpr std::chrono::milliseconds kMaxTimeout{24LL * 60LL * 60LL * 1000LL};

[[nodiscard]] std::string owned(std::string_view value) {
    std::string out;
    out.assign(value.data(), value.size());
    return out;
}

[[nodiscard]] Status python_error(ErrorCode code,
                                  std::string message,
                                  std::string field_path,
                                  std::string suggestion) {
    return Status::Error(code,
                         std::move(message),
                         "python",
                         {},
                         {},
                         std::move(field_path),
                         std::move(suggestion));
}

[[nodiscard]] bool contains_nul(std::string_view text) noexcept {
    return text.find('\0') != std::string_view::npos;
}

[[nodiscard]] bool parse_json_payload(const DataPayload& payload) {
    const auto text = std::string(payload.begin(), payload.end());
    const auto parsed = nlohmann::json::parse(text, nullptr, false);
    return !parsed.is_discarded();
}

[[nodiscard]] bool path_has_parent_ref(const std::filesystem::path& path) {
    return std::any_of(path.begin(), path.end(), [](const std::filesystem::path& part) {
        return part == "..";
    });
}

[[nodiscard]] bool path_has_nul(const std::filesystem::path& path) {
    return contains_nul(path.string());
}

[[nodiscard]] std::filesystem::path normalized_absolute(std::filesystem::path path) {
    std::error_code ec;
    auto absolute = path.is_absolute() ? std::move(path)
                                       : std::filesystem::absolute(path, ec);
    if (ec) return {};
    return absolute.lexically_normal();
}

[[nodiscard]] bool path_inside_root(const std::filesystem::path& candidate,
                                    const std::filesystem::path& root) {
    const auto normalized_candidate = normalized_absolute(candidate);
    const auto normalized_root = normalized_absolute(root);
    if (normalized_candidate.empty() || normalized_root.empty()) return false;

    auto cand_it = normalized_candidate.begin();
    auto root_it = normalized_root.begin();
    for (; root_it != normalized_root.end(); ++root_it, ++cand_it) {
        if (cand_it == normalized_candidate.end() || *cand_it != *root_it) return false;
    }
    return true;
}

[[nodiscard]] std::string payload_to_string(const DataPayload& payload) {
    return std::string(payload.begin(), payload.end());
}

[[nodiscard]] DataPayload string_to_payload(std::string_view text) {
    return DataPayload(text.begin(), text.end());
}

[[nodiscard]] schema::Field python_field(std::string name,
                                         schema::FieldType type,
                                         bool required,
                                         std::string description) {
    schema::Field field;
    field.name = std::move(name);
    field.type = type;
    field.required = required;
    field.description = std::move(description);
    return field;
}

[[nodiscard]] plugin::NodeManifest python_node_manifest() {
    plugin::NodeManifest manifest;
    manifest.id = owned(kPythonExternalNodeId);
    manifest.display_name = "External Python Worker";
    manifest.parameter_schemas = {owned(kPythonWorkerSpecSchemaId)};
    manifest.input_schemas = {owned(kPythonJsonSchemaId)};
    manifest.output_schemas = {owned(kPythonJsonSchemaId)};
    manifest.input_modes = {plugin::InputMode::kMemory, plugin::InputMode::kOfflineFile};
    manifest.streaming_modes = {plugin::StreamingMode::kNone};
    return manifest;
}

[[nodiscard]] types::PinType python_pin_type() {
    types::PinType type;
    type.id = owned(kPythonJsonTypeId);
    type.schema_id = owned(kPythonJsonSchemaId);
    type.contract_version = 1;
    return type;
}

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
        const auto parsed = nlohmann::json::parse(text, nullptr, false);
        if (parsed.is_discarded()) {
            return Result<nlohmann::json>::Error(python_error(
                ErrorCode::kJsonSyntax,
                "PythonDataRef JSON payload is malformed",
                owned(field_path) + ".payload",
                "Provide a UTF-8 JSON payload for encoding=json."));
        }
        j["payload"] = parsed;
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
            ErrorCode::kTypeMismatch,
            "PythonDataRef must be a JSON object",
            owned(field_path),
            "Use an object with schema_id, type_id, contract_version, encoding, and payload/path."));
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
                    ErrorCode::kFieldMissing,
                    "PythonDataRef JSON payload is missing",
                    owned(field_path) + ".payload",
                    "Provide payload for encoding=json."));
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
            ErrorCode::kParseError,
            std::string("PythonDataRef cannot be decoded: ") + e.what(),
            owned(field_path),
            "Check PythonDataRef field types."));
    }
    return Result<PythonDataRef>::Ok(std::move(ref));
}

[[nodiscard]] Status validate_protocol(std::string_view protocol,
                                       std::string_view field_path) {
    if (protocol != kPythonProtocolVersion) {
        return python_error(ErrorCode::kPluginVersionMismatch,
                            "unsupported Python Worker protocol version",
                            owned(field_path),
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

[[nodiscard]] PythonEnvironmentSpec effective_environment_spec(const PythonWorkerSpec& spec) {
    auto environment = spec.environment_spec;
    if (environment.environment_id.empty()) environment.environment_id = "default";
    if (!spec.python_executable.empty()) {
        environment.python_executable = spec.python_executable;
    }
    for (const auto& [key, value] : spec.environment) {
        environment.environment[key] = value;
    }
    return environment;
}

[[nodiscard]] char path_list_separator() noexcept {
#ifdef _WIN32
    return ';';
#else
    return ':';
#endif
}

void hash_text(std::uint64_t& hash, std::string_view text) noexcept {
    constexpr std::uint64_t kPrime = 1099511628211ULL;
    for (const char ch : text) {
        hash ^= static_cast<unsigned char>(ch);
        hash *= kPrime;
    }
    hash ^= 0xFFU;
    hash *= kPrime;
}

[[nodiscard]] std::string hex64(std::uint64_t value) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string out(16U, '0');
    for (std::size_t index = 0; index < out.size(); ++index) {
        const auto shift = static_cast<unsigned>((out.size() - index - 1U) * 4U);
        out[index] = digits[(value >> shift) & 0x0FULL];
    }
    return out;
}

[[nodiscard]] std::filesystem::path canonical_existing_path(const std::filesystem::path& path) {
    std::error_code ec;
    auto canonical = std::filesystem::canonical(path, ec);
    if (ec) return normalized_absolute(path);
    return canonical.lexically_normal();
}

[[nodiscard]] std::string join_path_entries(
    const std::vector<std::filesystem::path>& paths) {
    std::string joined;
    for (const auto& path : paths) {
        if (!joined.empty()) joined.push_back(path_list_separator());
        joined += canonical_existing_path(path).string();
    }
    return joined;
}

void prepend_environment_path(std::unordered_map<std::string, std::string>& environment,
                              std::string key,
                              const std::vector<std::filesystem::path>& paths) {
    if (paths.empty()) return;
    auto prefix = join_path_entries(paths);
    if (prefix.empty()) return;
    const auto it = environment.find(key);
    if (it != environment.end() && !it->second.empty()) {
        prefix.push_back(path_list_separator());
        prefix += it->second;
    }
    environment[std::move(key)] = std::move(prefix);
}

[[nodiscard]] std::string environment_fingerprint(
    const PythonResolvedEnvironment& environment) {
    constexpr std::uint64_t kOffset = 14695981039346656037ULL;
    std::uint64_t hash = kOffset;

    hash_text(hash, "python-env-v1");
    hash_text(hash, environment.environment_id);
    hash_text(hash, canonical_existing_path(environment.python_executable).string());

    std::vector<std::pair<std::string, std::string>> entries;
    entries.reserve(environment.environment.size());
    for (const auto& entry : environment.environment) entries.emplace_back(entry);
    std::sort(entries.begin(), entries.end());
    for (const auto& [key, value] : entries) {
        hash_text(hash, key);
        hash_text(hash, value);
    }

    return "python-env-v1:" + hex64(hash);
}

[[nodiscard]] std::string join_u64_vector(const std::vector<std::uint64_t>& values) {
    std::string out;
    for (const auto value : values) {
        if (!out.empty()) out.push_back(',');
        out += std::to_string(value);
    }
    return out;
}

[[nodiscard]] Status validate_environment_map(
    const std::unordered_map<std::string, std::string>& environment,
    std::string_view field_path) {
    for (const auto& [key, value] : environment) {
        if (key.empty() || contains_nul(key) || contains_nul(value) ||
            key.find('=') != std::string::npos) {
            return python_error(ErrorCode::kInvalidArgument,
                                "Python worker environment entry is invalid",
                                owned(field_path) + "." + key,
                                "Use non-empty environment keys without '=' or embedded NUL bytes.");
        }
    }
    return Status::Ok();
}

[[nodiscard]] Status validate_environment_path_entries(
    const std::vector<std::filesystem::path>& entries,
    std::string_view field_path) {
    std::error_code ec;
    for (std::size_t index = 0; index < entries.size(); ++index) {
        const auto& path = entries[index];
        const auto indexed = owned(field_path) + "." + std::to_string(index);
        if (path.empty() || path_has_nul(path)) {
            return python_error(ErrorCode::kInvalidArgument,
                                "Python environment path entry is invalid",
                                indexed,
                                "Use non-empty path entries without embedded NUL bytes.");
        }
        if (!std::filesystem::exists(path, ec) || !std::filesystem::is_directory(path, ec)) {
            return python_error(ErrorCode::kFileNotFound,
                                "Python environment path entry does not exist",
                                indexed,
                                "Provide an existing directory for PATH/PYTHONPATH injection.");
        }
    }
    return Status::Ok();
}

[[nodiscard]] Status validate_data_ref_basic(const PythonDataRef& ref,
                                             std::string_view field_path) {
    if (ref.schema_id.empty()) {
        return python_error(ErrorCode::kInvalidArgument,
                            "PythonDataRef schema_id is empty",
                            owned(field_path) + ".schema_id",
                            "Bind every worker payload to a schema contract.");
    }
    if (ref.type_id.empty()) {
        return python_error(ErrorCode::kInvalidArgument,
                            "PythonDataRef type_id is empty",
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
        return python_error(ErrorCode::kInvalidArgument,
                            "PythonDataRef encoding is empty",
                            owned(field_path) + ".encoding",
                            "Use encoding=json for inline payloads or an explicit artifact encoding.");
    }
    if (contains_nul(ref.schema_id) || contains_nul(ref.type_id) ||
        contains_nul(ref.encoding) || contains_nul(ref.dtype) ||
        contains_nul(ref.sha256)) {
        return python_error(ErrorCode::kInvalidArgument,
                            "PythonDataRef contains a NUL byte",
                            owned(field_path),
                            "Remove embedded NUL bytes from protocol fields.");
    }
    if (ref.encoding == "json" && !parse_json_payload(ref.payload)) {
        return python_error(ErrorCode::kJsonSyntax,
                            "PythonDataRef payload is not valid JSON",
                            owned(field_path) + ".payload",
                            "Provide a UTF-8 JSON value for encoding=json.");
    }
    if (ref.encoding != "json" && ref.encoding != "npy_file" && ref.encoding != "file_ref") {
        return python_error(ErrorCode::kInvalidArgument,
                            "PythonDataRef encoding is unsupported",
                            owned(field_path) + ".encoding",
                            "Use json, npy_file, or file_ref in the M09 worker bridge.");
    }
    return Status::Ok();
}

[[nodiscard]] std::string status_code_for_python_status(const Status& status) {
    switch (status.code()) {
    case ErrorCode::kTimeout: return "OO-PYTHON-TIMEOUT-001";
    case ErrorCode::kPluginError: return "OO-PYTHON-EXIT-001";
    case ErrorCode::kPluginVersionMismatch: return "OO-PYTHON-PROTOCOL-001";
    case ErrorCode::kJsonSyntax:
    case ErrorCode::kParseError:
    case ErrorCode::kTypeMismatch:
    case ErrorCode::kFieldMissing:
        return "OO-PYTHON-PROTOCOL-002";
    case ErrorCode::kInvalidArgument: return "OO-PYTHON-SPEC-001";
    case ErrorCode::kResourceExhausted: return "OO-PYTHON-RESOURCE-001";
    case ErrorCode::kFileNotFound: return "OO-PYTHON-FILE-001";
    case ErrorCode::kIoError: return "OO-PYTHON-IO-001";
    default: return "OO-PYTHON-RUNTIME-001";
    }
}

void emit_python_diagnostic(runtime::RunContext& context,
                            const compiler::PlanNode& node,
                            const Status& status) {
    diagnostics::Diagnostic diagnostic;
    diagnostic.severity = diagnostics::Severity::kError;
    diagnostic.code = status_code_for_python_status(status);
    diagnostic.message = status.message();
    diagnostic.run_id = context.run_id();
    diagnostic.node_id = node.node_id;
    diagnostic.pin_id = status.pin_id();
    diagnostic.field_path = status.field_path();
    diagnostic.suggestion = status.suggestion();
    context.diagnostic_sink().emit(std::move(diagnostic));
}

void emit_worker_diagnostics(runtime::RunContext& context,
                             const compiler::PlanNode& node,
                             const std::vector<diagnostics::Diagnostic>& diagnostics) {
    for (auto diagnostic : diagnostics) {
        if (diagnostic.run_id.empty()) diagnostic.run_id = context.run_id();
        if (diagnostic.node_id.empty()) diagnostic.node_id = node.node_id;
        context.diagnostic_sink().emit(std::move(diagnostic));
    }
}

[[nodiscard]] const compiler::PlanPinContract* find_output_pin(
    const compiler::PlanNode& node,
    std::string_view output_pin_id) noexcept {
    const auto it = std::find_if(node.outputs.begin(), node.outputs.end(), [&](const auto& pin) {
        return pin.pin_id == output_pin_id;
    });
    return it == node.outputs.end() ? nullptr : &(*it);
}

[[nodiscard]] std::optional<PythonWorkerSpec> spec_for_node(const PythonWorkerOptions& options,
                                                            const compiler::PlanNode& node) {
    const auto by_node = options.specs_by_node_id.find(node.node_id);
    if (by_node != options.specs_by_node_id.end()) return by_node->second;
    const auto by_manifest = options.specs_by_manifest_node_id.find(node.manifest_node_id);
    if (by_manifest != options.specs_by_manifest_node_id.end()) return by_manifest->second;
    return std::nullopt;
}

[[nodiscard]] std::vector<std::string> python_manifest_ids(const PythonWorkerOptions& options) {
    std::vector<std::string> ids;
    ids.push_back(options.default_manifest_node_id);
    for (const auto& [manifest_id, _] : options.specs_by_manifest_node_id) {
        ids.push_back(manifest_id);
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

[[nodiscard]] Result<PythonDataRef> python_input_for_node(const PythonWorkerOptions& options,
                                                          const compiler::PlanNode& node,
                                                          runtime::RunContext& context) {
    const auto default_it = options.default_inputs_by_node_id.find(node.node_id);
    const auto default_payload = default_it == options.default_inputs_by_node_id.end()
        ? options.default_input_payload
        : default_it->second;

    auto make_ref = [](const compiler::PlanPinContract& pin, DataPayload payload) {
        PythonDataRef ref;
        ref.schema_id = pin.schema_id.empty() ? owned(kPythonJsonSchemaId) : pin.schema_id;
        ref.type_id = pin.type_id.empty() ? owned(kPythonJsonTypeId) : pin.type_id;
        ref.contract_version = pin.contract_version == 0U ? 1U : pin.contract_version;
        ref.encoding = "json";
        ref.payload = std::move(payload);
        return ref;
    };

    if (node.inputs.empty()) {
        compiler::PlanPinContract pin;
        pin.pin_id = owned(kPythonInputPinId);
        pin.schema_id = owned(kPythonJsonSchemaId);
        pin.type_id = owned(kPythonJsonTypeId);
        pin.contract_version = 1;
        return Result<PythonDataRef>::Ok(make_ref(pin, default_payload));
    }
    if (node.inputs.size() != 1U) {
        return Result<PythonDataRef>::Error(python_error(
            ErrorCode::kInvalidArgument,
            "Python worker node supports exactly one input pin in this slice",
            "inputs",
            "Use one canonical JSON input payload for the M09 first Python Worker slice."));
    }

    const auto& input = node.inputs.front();
    const auto bindings = context.data_input_bindings(node.node_id);
    const auto binding_it = std::find_if(bindings.begin(), bindings.end(), [&](const auto& binding) {
        return binding.target_pin_id == input.pin_id;
    });
    if (binding_it == bindings.end()) {
        return Result<PythonDataRef>::Error(python_error(
            ErrorCode::kMissingDependency,
            "Python worker input has no upstream data binding",
            "edges",
            "Connect the Python input pin or provide a default worker input."));
    }
    if (context.has_data(node.node_id, input.pin_id, input.schema_id, input.type_id)) {
        return Result<PythonDataRef>::Ok(make_ref(
            input,
            context.get_data(node.node_id, input.pin_id, input.schema_id, input.type_id)));
    }
    if (!context.has_data(binding_it->source_node_id,
                          binding_it->source_pin_id,
                          binding_it->schema_id,
                          binding_it->source_type_id)) {
        return Result<PythonDataRef>::Error(python_error(
            ErrorCode::kMissingDependency,
            "Python worker upstream payload is missing",
            "data",
            "Ensure the upstream node writes the Python input payload."));
    }
    return Result<PythonDataRef>::Ok(make_ref(
        input,
        context.get_data(binding_it->source_node_id,
                         binding_it->source_pin_id,
                         binding_it->schema_id,
                         binding_it->source_type_id)));
}

[[nodiscard]] std::filesystem::path python_artifact_candidate_path(
    const PythonWorkerSpec& spec,
    const PythonDataRef& ref) {
    return ref.path.is_absolute() ? ref.path : spec.staging_root / ref.path;
}

[[nodiscard]] Result<std::uint64_t> python_artifact_file_size(
    const std::filesystem::path& path,
    std::string_view field_path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        return Result<std::uint64_t>::Error(python_error(
            ErrorCode::kIoError,
            "Python artifact file size cannot be read",
            owned(field_path) + ".path",
            "Check artifact file permissions before publishing the descriptor."));
    }
    return Result<std::uint64_t>::Ok(static_cast<std::uint64_t>(size));
}

[[nodiscard]] Result<std::string> python_artifact_file_digest(
    const std::filesystem::path& path,
    std::string_view field_path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return Result<std::string>::Error(python_error(
            ErrorCode::kFileNotFound,
            "Python artifact file cannot be opened for digest",
            owned(field_path) + ".path",
            "Write the artifact file before publishing the descriptor."));
    }

    hashing::HashBuilder builder;
    std::array<char, std::size_t{64U} * 1024U> buffer{};
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto read_count = input.gcount();
        if (read_count > 0) {
            builder.update(buffer.data(), static_cast<std::size_t>(read_count));
        }
    }
    if (input.bad()) {
        return Result<std::string>::Error(python_error(
            ErrorCode::kIoError,
            "Python artifact file cannot be read for digest",
            owned(field_path) + ".path",
            "Check artifact file permissions and retry."));
    }
    return Result<std::string>::Ok("openocean-fp256:" + builder.finalize().to_hex());
}

[[nodiscard]] std::string python_artifact_digest_text(const PythonDataRef& ref) {
    if (ref.sha256.empty()) return {};
    if (ref.sha256.rfind("sha256:", 0U) == 0U) return ref.sha256;
    return "sha256:" + ref.sha256;
}

[[nodiscard]] std::string python_artifact_media_type(const PythonDataRef& ref) {
    if (ref.encoding == "npy_file") return "application/x-npy";
    if (ref.encoding == "file_ref") return "application/octet-stream";
    return "application/octet-stream";
}

[[nodiscard]] Result<artifact::ArtifactDescriptor> python_artifact_descriptor_for_data_ref(
    const PythonDataRef& ref,
    const PythonWorkerSpec& spec,
    const compiler::PlanNode& node,
    std::string_view output_pin_id,
    std::string_view effective_cache_identity,
    std::string_view field_path) {
    const auto artifact_path = python_artifact_candidate_path(spec, ref);
    auto size = python_artifact_file_size(artifact_path, field_path);
    if (size.is_error()) return Result<artifact::ArtifactDescriptor>::Error(size.status());

    auto digest = python_artifact_digest_text(ref);
    if (digest.empty()) {
        auto computed = python_artifact_file_digest(artifact_path, field_path);
        if (computed.is_error()) {
            return Result<artifact::ArtifactDescriptor>::Error(computed.status());
        }
        digest = std::move(computed).value();
    }

    artifact::ArtifactDescriptor descriptor;
    descriptor.artifact.artifact_id = node.node_id + "." + owned(output_pin_id);
    descriptor.artifact.schema_id = ref.schema_id;
    descriptor.artifact.schema_version = std::to_string(ref.contract_version);
    descriptor.artifact.media_type = python_artifact_media_type(ref);
    descriptor.artifact.artifact_uri =
        "artifact://python/" + node.node_id + "/" + owned(output_pin_id);
    descriptor.artifact.digest = std::move(digest);
    descriptor.artifact.size_bytes = size.value();
    descriptor.artifact.producer_node_id = node.node_id;
    descriptor.artifact.producer_plugin_id =
        node.plugin_id.empty() ? owned(kPythonPluginId) : node.plugin_id;
    descriptor.artifact.producer_plugin_version = owned(effective_cache_identity);

    descriptor.transport.kind = artifact::ArtifactTransportKind::kFile;
    descriptor.transport.root_id = "python.staging_root";
    descriptor.transport.path = ref.path;
    descriptor.transport.content_encoding = ref.encoding;
    descriptor.transport.mmap_hint = ref.encoding == "npy_file";
    descriptor.transport.attributes["dtype"] = ref.dtype;
    descriptor.transport.attributes["shape"] = join_u64_vector(ref.shape);
    if (!ref.sha256.empty()) descriptor.transport.attributes["sha256"] = ref.sha256;

    descriptor.attributes["python.type_id"] = ref.type_id;
    descriptor.attributes["python.contract_version"] = std::to_string(ref.contract_version);

    artifact::ArtifactPathPolicy policy;
    policy.base_root = spec.staging_root;
    policy.allowed_roots = spec.allowed_artifact_roots;
    policy.allow_path_traversal = spec.allow_path_traversal;
    policy.require_existing_file = true;
    policy.require_size_match = true;
    auto status = artifact::validate_artifact_descriptor(descriptor, policy);
    if (!status.ok()) return Result<artifact::ArtifactDescriptor>::Error(std::move(status));

    return Result<artifact::ArtifactDescriptor>::Ok(std::move(descriptor));
}

[[nodiscard]] Result<DataPayload> runtime_payload_for_data_ref(
    const PythonDataRef& ref,
    const PythonWorkerSpec& spec,
    const compiler::PlanNode& node,
    std::string_view output_pin_id,
    std::string_view effective_cache_identity,
    std::string_view field_path) {
    if (ref.encoding == "json") {
        return Result<DataPayload>::Ok(ref.payload);
    }

    auto descriptor = python_artifact_descriptor_for_data_ref(ref,
                                                              spec,
                                                              node,
                                                              output_pin_id,
                                                              effective_cache_identity,
                                                              field_path);
    if (descriptor.is_error()) return Result<DataPayload>::Error(descriptor.status());
    return Result<DataPayload>::Ok(string_to_payload(
        artifact::artifact_descriptor_to_json(descriptor.value())));
}

[[nodiscard]] std::map<std::string, std::string> python_node_provenance_attributes(
    const PythonWorkerSpec& spec,
    const PythonResolvedEnvironment& resolved_environment,
    std::string_view effective_cache_identity) {
    const auto pipe = effective_pipe_contract(spec);
    std::map<std::string, std::string> attributes;
    attributes["python.protocol"] = std::string(kPythonProtocolVersion);
    attributes["python.cache_identity"] = spec.cache_identity;
    attributes["python.effective_cache_identity"] = std::string(effective_cache_identity);
    attributes["python.environment_id"] = resolved_environment.environment_id;
    attributes["python.environment_fingerprint"] = resolved_environment.fingerprint;
    attributes["python.python_executable"] = resolved_environment.python_executable.string();
    attributes["python.worker_script"] = canonical_existing_path(spec.worker_script).string();
    attributes["python.argument_count"] = std::to_string(spec.arguments.size());
    attributes["python.output_pin_id"] = spec.output_pin_id;
    attributes["python.pipe.transport"] = pipe.transport;
    attributes["python.pipe.request_stream"] = pipe.request_stream;
    attributes["python.pipe.response_stream"] = pipe.response_stream;
    attributes["python.pipe.error_stream"] = pipe.error_stream;
    attributes["python.pipe.framing"] = pipe.framing;
    attributes["python.pipe.encoding"] = pipe.encoding;
    attributes["python.pipe.stderr_policy"] = pipe.stderr_policy;
    attributes["python.pipe.protocol_version"] = pipe.protocol_version;
    attributes["python.pipe.max_message_bytes"] = std::to_string(pipe.max_message_bytes);
    return attributes;
}

[[nodiscard]] std::map<std::string, std::string> python_output_provenance_attributes(
    const std::string& pin_id,
    const PythonDataRef& ref) {
    std::map<std::string, std::string> attributes;
    const auto prefix = "python.output." + pin_id + ".";
    attributes[prefix + "schema_id"] = ref.schema_id;
    attributes[prefix + "type_id"] = ref.type_id;
    attributes[prefix + "contract_version"] = std::to_string(ref.contract_version);
    attributes[prefix + "encoding"] = ref.encoding;
    if (ref.encoding != "json") {
        attributes[prefix + "path"] = ref.path.string();
        attributes[prefix + "dtype"] = ref.dtype;
        attributes[prefix + "shape"] = join_u64_vector(ref.shape);
        if (!ref.sha256.empty()) attributes[prefix + "sha256"] = ref.sha256;
    }
    return attributes;
}

#ifdef _WIN32
class UniqueHandle {
public:
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE handle) : handle_(handle) {}
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    UniqueHandle(UniqueHandle&& rhs) noexcept : handle_(rhs.release()) {}
    UniqueHandle& operator=(UniqueHandle&& rhs) noexcept {
        if (this != &rhs) reset(rhs.release());
        return *this;
    }
    ~UniqueHandle() { reset(); }

    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    [[nodiscard]] bool valid() const noexcept {
        return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE;
    }
    [[nodiscard]] HANDLE release() noexcept {
        HANDLE out = handle_;
        handle_ = nullptr;
        return out;
    }
    void reset(HANDLE handle = nullptr) noexcept {
        if (valid()) CloseHandle(handle_);
        handle_ = handle;
    }

private:
    HANDLE handle_ = nullptr;
};

[[nodiscard]] std::string quote_windows_arg(std::string_view arg) {
    if (arg.empty()) return "\"\"";
    const bool needs_quotes = arg.find_first_of(" \t\n\v\"") != std::string_view::npos;
    if (!needs_quotes) return std::string(arg);

    std::string result = "\"";
    std::size_t backslashes = 0;
    for (const char ch : arg) {
        if (ch == '\\') {
            ++backslashes;
        } else if (ch == '"') {
            result.append(backslashes * 2U + 1U, '\\');
            result.push_back(ch);
            backslashes = 0;
        } else {
            result.append(backslashes, '\\');
            backslashes = 0;
            result.push_back(ch);
        }
    }
    result.append(backslashes * 2U, '\\');
    result.push_back('"');
    return result;
}

[[nodiscard]] std::string build_windows_command_line(
    const std::filesystem::path& python_executable,
    const PythonWorkerSpec& spec) {
    std::string command_line = quote_windows_arg(python_executable.string());
    command_line.push_back(' ');
    command_line += quote_windows_arg(spec.worker_script.string());
    for (const auto& arg : spec.arguments) {
        command_line.push_back(' ');
        command_line += quote_windows_arg(arg);
    }
    return command_line;
}

[[nodiscard]] std::vector<char> build_windows_environment_block(
    const std::unordered_map<std::string, std::string>& overrides) {
    std::map<std::string, std::string, std::less<>> env;
    LPCH raw = GetEnvironmentStringsA();
    if (raw != nullptr) {
        for (LPCH current = raw; *current != '\0'; current += std::strlen(current) + 1U) {
            const std::string entry(current);
            const auto pos = entry.find('=');
            if (pos == std::string::npos || pos == 0U) continue;
            env[entry.substr(0U, pos)] = entry.substr(pos + 1U);
        }
        FreeEnvironmentStringsA(raw);
    }
    for (const auto& [key, value] : overrides) {
        if (!key.empty()) env[key] = value;
    }

    std::vector<char> block;
    for (const auto& [key, value] : env) {
        const auto entry = std::string(key).append("=").append(value);
        block.insert(block.end(), entry.begin(), entry.end());
        block.push_back('\0');
    }
    block.push_back('\0');
    return block;
}

void read_windows_pipe(HANDLE pipe,
                       std::size_t max_bytes,
                       std::string& output,
                       bool& truncated, const std::atomic<bool>& stop) {
    truncated = false;
    std::array<char, 4096> buffer{};
    auto drain_deadline = std::chrono::steady_clock::time_point::max();
    while (process::detail::wait_readable_bounded(pipe, stop, drain_deadline)) {
        DWORD read = 0;
        const BOOL ok = ReadFile(pipe, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr);
        if (!ok || read == 0U) break;
        const auto available = max_bytes > output.size() ? max_bytes - output.size() : 0U;
        const auto take = std::min<std::size_t>(available, read);
        if (take > 0U) output.append(buffer.data(), take);
        if (take < read) truncated = true;
    }
}

[[nodiscard]] bool write_windows_pipe(HANDLE pipe, std::string_view data) {
    std::size_t written_total = 0;
    while (written_total < data.size()) {
        const auto remaining = data.size() - written_total;
        const auto chunk = std::min<std::size_t>(remaining,
                                                 std::numeric_limits<DWORD>::max());
        DWORD written = 0;
        const BOOL ok = WriteFile(pipe,
                                  data.data() + written_total,
                                  static_cast<DWORD>(chunk),
                                  &written,
                                  nullptr);
        if (!ok || written == 0U) return false;
        written_total += written;
    }
    return true;
}
#else
[[nodiscard]] std::vector<std::string> build_posix_environment(
    const std::unordered_map<std::string, std::string>& overrides) {
    std::map<std::string, std::string, std::less<>> env;
    for (char** current = environ; current != nullptr && *current != nullptr; ++current) {
        const std::string entry(*current);
        const auto pos = entry.find('=');
        if (pos == std::string::npos || pos == 0U) continue;
        env[entry.substr(0U, pos)] = entry.substr(pos + 1U);
    }
    for (const auto& [key, value] : overrides) {
        if (!key.empty()) env[key] = value;
    }

    std::vector<std::string> entries;
    entries.reserve(env.size());
    for (const auto& [key, value] : env) entries.push_back(std::string(key).append("=").append(value));
    return entries;
}

void read_posix_fd(int fd,
                   std::size_t max_bytes,
                   std::string& output,
                   bool& truncated, const std::atomic<bool>& stop) {
    truncated = false;
    std::array<char, 4096> buffer{};
    auto drain_deadline = std::chrono::steady_clock::time_point::max();
    while (process::detail::wait_readable_bounded(fd, stop, drain_deadline)) {
        const auto read = ::read(fd, buffer.data(), buffer.size());
        if (read <= 0) break;
        const auto available = max_bytes > output.size() ? max_bytes - output.size() : 0U;
        const auto take = std::min<std::size_t>(available, static_cast<std::size_t>(read));
        if (take > 0U) output.append(buffer.data(), take);
        if (take < static_cast<std::size_t>(read)) truncated = true;
    }
    ::close(fd);
}


#endif

[[nodiscard]] std::string first_non_empty_line(std::string_view text) {
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto end = text.find('\n', pos);
        auto line = text.substr(pos, end == std::string_view::npos ? text.size() - pos : end - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (!line.empty()) return std::string(line);
        if (end == std::string_view::npos) break;
        pos = end + 1U;
    }
    return {};
}

}  // namespace

plugin::PluginManifest python_plugin_manifest() {
    plugin::PluginManifest manifest;
    manifest.plugin_id = owned(kPythonPluginId);
    manifest.name = "OpenOcean Python Worker";
    manifest.version = "0.9.0";
    manifest.abi_version = "m09";
    manifest.runtime_requirements = {plugin::RuntimeRequirement{"openocean.runtime", ">=0.8"}};
    manifest.nodes = {python_node_manifest()};
    return manifest;
}

std::vector<schema::Schema> python_schemas() {
    schema::Schema json_payload;
    json_payload.name = owned(kPythonJsonSchemaId);
    json_payload.version = 1;
    json_payload.description =
        "Generic JSON payload exchanged between Blueprint nodes and isolated Python workers.";
    json_payload.fields = {
        python_field("payload",
                     schema::FieldType::kObject,
                     false,
                     "Optional envelope for arbitrary Python input or output JSON."),
    };

    schema::Schema spec;
    spec.name = owned(kPythonWorkerSpecSchemaId);
    spec.version = 1;
    spec.description =
        "Process-isolated Python worker launch, protocol, timeout, artifact, and cache contract.";
    spec.fields = {
        python_field("python_executable", schema::FieldType::kString, true, "Trusted Python interpreter path."),
        python_field("worker_script", schema::FieldType::kString, true, "Trusted worker entry script."),
        python_field("arguments", schema::FieldType::kArray, false, "Additional worker arguments."),
        python_field("staging_root", schema::FieldType::kString, false, "Writable staging root directory."),
        python_field("allowed_artifact_roots", schema::FieldType::kArray, false, "Allowed artifact roots."),
        python_field("environment", schema::FieldType::kObject, false, "Worker environment overrides."),
        python_field("environment_spec", schema::FieldType::kObject, false, "Resolved Python environment contract."),
        python_field("pipe_contract", schema::FieldType::kObject, false, "Explicit stdio pipe transport contract."),
        python_field("protocol_version", schema::FieldType::kString, true, "Protocol version."),
        python_field("output_pin_id", schema::FieldType::kString, false, "Output pin receiving worker result."),
        python_field("cache_identity", schema::FieldType::kString, true, "Stable worker contract identity."),
        python_field("timeout_millis", schema::FieldType::kInt64, false, "Process timeout in milliseconds."),
        python_field("max_stdout_bytes", schema::FieldType::kInt64, false, "Captured stdout byte limit."),
        python_field("max_stderr_bytes", schema::FieldType::kInt64, false, "Captured stderr byte limit."),
        python_field("max_message_bytes", schema::FieldType::kInt64, false, "Single protocol message byte limit."),
        python_field("allow_path_traversal", schema::FieldType::kBool, false, "Allow trusted tests to escape staging."),
    };

    return {json_payload, spec};
}

std::vector<types::PinType> python_pin_types() {
    return {python_pin_type()};
}

types::TypeRegistry python_type_registry() {
    types::TypeRegistry registry;
    for (auto type : python_pin_types()) {
        const auto result = registry.register_type(std::move(type));
        if (!result.ok()) throw std::logic_error("python PinType registration failed");
    }
    return registry;
}

Status validate_python_pipe_contract(const PythonPipeContract& contract) {
    const auto check = [&](std::string_view actual,
                           std::string_view expected,
                           std::string field_path,
                           const std::string& label) -> Status {
        if (actual != expected) {
            return python_error(ErrorCode::kInvalidArgument,
                                "Python pipe contract " + label + " is unsupported",
                                std::move(field_path),
                                "Use " + owned(expected) + " for the M09 stdio pipe worker contract.");
        }
        return Status::Ok();
    };

    if (contains_nul(contract.transport) ||
        contains_nul(contract.request_stream) ||
        contains_nul(contract.response_stream) ||
        contains_nul(contract.error_stream) ||
        contains_nul(contract.framing) ||
        contains_nul(contract.encoding) ||
        contains_nul(contract.stderr_policy) ||
        contains_nul(contract.protocol_version)) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python pipe contract contains a NUL byte",
                            "pipe_contract",
                            "Remove embedded NUL bytes from pipe contract fields.");
    }
    auto status = check(contract.transport,
                        kPythonPipeTransport,
                        "pipe_contract.transport",
                        "transport");
    if (!status.ok()) return status;
    status = check(contract.request_stream,
                   kPythonPipeRequestStream,
                   "pipe_contract.request_stream",
                   "request_stream");
    if (!status.ok()) return status;
    status = check(contract.response_stream,
                   kPythonPipeResponseStream,
                   "pipe_contract.response_stream",
                   "response_stream");
    if (!status.ok()) return status;
    status = check(contract.error_stream,
                   kPythonPipeErrorStream,
                   "pipe_contract.error_stream",
                   "error_stream");
    if (!status.ok()) return status;
    status = check(contract.framing,
                   kPythonPipeFraming,
                   "pipe_contract.framing",
                   "framing");
    if (!status.ok()) return status;
    status = check(contract.encoding,
                   kPythonPipeEncoding,
                   "pipe_contract.encoding",
                   "encoding");
    if (!status.ok()) return status;
    status = check(contract.stderr_policy,
                   kPythonPipeStderrPolicy,
                   "pipe_contract.stderr_policy",
                   "stderr_policy");
    if (!status.ok()) return status;
    status = validate_protocol(contract.protocol_version, "pipe_contract.protocol_version");
    if (!status.ok()) return status;
    if (contract.max_message_bytes == 0U) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python pipe contract max_message_bytes must be positive",
                            "pipe_contract.max_message_bytes",
                            "Set a positive protocol message byte limit.");
    }
    return Status::Ok();
}

Status validate_python_environment_spec(const PythonEnvironmentSpec& spec) {
    if (spec.environment_id.empty()) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python environment_id is empty",
                            "environment_spec.environment_id",
                            "Use a stable environment id for audit and cache identity.");
    }
    if (contains_nul(spec.environment_id)) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python environment_id contains a NUL byte",
                            "environment_spec.environment_id",
                            "Remove embedded NUL bytes from environment_id.");
    }
    if (spec.python_executable.empty()) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python executable is empty",
                            "python_executable",
                            "Provide an absolute path to a trusted Python interpreter.");
    }
    if (path_has_nul(spec.python_executable)) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python executable contains a NUL byte",
                            "python_executable",
                            "Remove embedded NUL bytes from the interpreter path.");
    }

    std::error_code ec;
    if (!std::filesystem::exists(spec.python_executable, ec) ||
        !std::filesystem::is_regular_file(spec.python_executable, ec)) {
        return python_error(ErrorCode::kFileNotFound,
                            "Python executable does not exist",
                            "python_executable",
                            "Provide an existing Python interpreter file path.");
    }

    auto status = validate_environment_map(spec.environment, "environment_spec.environment");
    if (!status.ok()) return status;
    status = validate_environment_path_entries(spec.path_entries,
                                               "environment_spec.path_entries");
    if (!status.ok()) return status;
    return validate_environment_path_entries(spec.python_path_entries,
                                             "environment_spec.python_path_entries");
}

Result<std::string> python_worker_effective_cache_identity(const PythonWorkerSpec& spec) {
    auto resolved_environment = PythonEnvResolver{}.resolve_worker_environment(spec);
    if (resolved_environment.is_error()) {
        return Result<std::string>::Error(resolved_environment.status());
    }
    auto pipe_status = validate_python_pipe_contract(effective_pipe_contract(spec));
    if (!pipe_status.ok()) return Result<std::string>::Error(std::move(pipe_status));

    const auto& resolved = resolved_environment.value();
    const auto pipe = effective_pipe_contract(spec);
    cache::FingerprintBuilder builder;
    builder.feed_param("kind", "python_worker_effective_cache_identity.v1");
    builder.feed_param("base_cache_identity", spec.cache_identity);
    builder.feed_param("environment_id", resolved.environment_id);
    builder.feed_param("environment_fingerprint", resolved.fingerprint);
    builder.feed_param("python_executable", resolved.python_executable.string());
    builder.feed_param("worker_script", canonical_existing_path(spec.worker_script).string());
    builder.feed_param("output_pin_id", spec.output_pin_id);
    builder.feed_param("protocol_version", spec.protocol_version);
    builder.feed_param("pipe.transport", pipe.transport);
    builder.feed_param("pipe.framing", pipe.framing);
    builder.feed_param("pipe.encoding", pipe.encoding);
    builder.feed_param("pipe.stderr_policy", pipe.stderr_policy);
    builder.feed_param("pipe.max_message_bytes", static_cast<std::int64_t>(pipe.max_message_bytes));
    for (std::size_t index = 0; index < spec.arguments.size(); ++index) {
        builder.feed_param("arguments." + std::to_string(index), spec.arguments[index]);
    }

    auto fingerprint = builder.finalize_checked();
    if (fingerprint.is_error()) return Result<std::string>::Error(fingerprint.status());
    return Result<std::string>::Ok(
        spec.cache_identity + ":python-worker:" + fingerprint.value().to_hex());
}

Result<PythonResolvedEnvironment> PythonEnvResolver::resolve(
    const PythonEnvironmentSpec& spec) const {
    auto status = validate_python_environment_spec(spec);
    if (!status.ok()) return Result<PythonResolvedEnvironment>::Error(std::move(status));

    PythonResolvedEnvironment resolved;
    resolved.environment_id = spec.environment_id;
    resolved.python_executable = canonical_existing_path(spec.python_executable);
    resolved.environment = spec.environment;
    prepend_environment_path(resolved.environment, "PATH", spec.path_entries);
    prepend_environment_path(resolved.environment, "PYTHONPATH", spec.python_path_entries);
    resolved.fingerprint = environment_fingerprint(resolved);
    return Result<PythonResolvedEnvironment>::Ok(std::move(resolved));
}

Result<PythonResolvedEnvironment> PythonEnvResolver::resolve_worker_environment(
    const PythonWorkerSpec& spec) const {
    return resolve(effective_environment_spec(spec));
}

Status validate_python_worker_spec(const PythonWorkerSpec& spec) {
    auto environment_status = validate_environment_map(spec.environment, "environment");
    if (!environment_status.ok()) return environment_status;

    auto resolved_environment = PythonEnvResolver{}.resolve_worker_environment(spec);
    if (resolved_environment.is_error()) return resolved_environment.status();

    std::error_code ec;
    if (spec.worker_script.empty()) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python worker_script is empty",
                            "worker_script",
                            "Provide a trusted Python worker script path.");
    }
    if (path_has_nul(spec.worker_script)) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python worker_script contains a NUL byte",
                            "worker_script",
                            "Remove embedded NUL bytes from the worker script path.");
    }
    if (!std::filesystem::exists(spec.worker_script, ec) ||
        !std::filesystem::is_regular_file(spec.worker_script, ec)) {
        return python_error(ErrorCode::kFileNotFound,
                            "Python worker_script does not exist",
                            "worker_script",
                            "Provide an existing worker script path.");
    }
    auto pipe_status = validate_python_pipe_contract(spec.pipe_contract);
    if (!pipe_status.ok()) return pipe_status;
    auto pipe_contract = effective_pipe_contract(spec);
    pipe_status = validate_python_pipe_contract(pipe_contract);
    if (!pipe_status.ok()) return pipe_status;
    if (spec.output_pin_id.empty()) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python output_pin_id is empty",
                            "output_pin_id",
                            "Bind worker output to a declared ExecutionPlan output pin.");
    }
    if (contains_nul(spec.output_pin_id)) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python output_pin_id contains a NUL byte",
                            "output_pin_id",
                            "Remove embedded NUL bytes from output_pin_id.");
    }
    if (spec.cache_identity.empty()) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python cache_identity is empty",
                            "cache_identity",
                            "Use a stable worker spec digest or semantic version.");
    }
    if (contains_nul(spec.cache_identity)) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python cache_identity contains a NUL byte",
                            "cache_identity",
                            "Remove embedded NUL bytes from cache_identity.");
    }
    if (spec.timeout <= std::chrono::milliseconds::zero() || spec.timeout > kMaxTimeout) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python worker timeout is outside allowed bounds",
                            "timeout",
                            "Use a positive timeout no larger than 24 hours.");
    }
    if (spec.max_stdout_bytes == 0U || spec.max_stderr_bytes == 0U ||
        spec.max_message_bytes == 0U) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python worker byte limits must be positive",
                            "max_bytes",
                            "Set positive stdout, stderr, and protocol message byte limits.");
    }
    for (std::size_t index = 0; index < spec.arguments.size(); ++index) {
        if (contains_nul(spec.arguments[index])) {
            return python_error(ErrorCode::kInvalidArgument,
                                "Python worker argument contains a NUL byte",
                                "arguments." + std::to_string(index),
                                "Remove embedded NUL bytes from worker arguments.");
        }
    }
    if (!spec.allow_path_traversal) {
        for (std::size_t index = 0; index < spec.allowed_artifact_roots.size(); ++index) {
            if (path_has_parent_ref(spec.allowed_artifact_roots[index]) ||
                path_has_nul(spec.allowed_artifact_roots[index])) {
                return python_error(ErrorCode::kInvalidArgument,
                                    "Python allowed artifact root is invalid",
                                    "allowed_artifact_roots." + std::to_string(index),
                                    "Use normalized trusted artifact root paths.");
            }
        }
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
    contract.max_message_bytes = j.value("max_message_bytes",
                                         static_cast<std::size_t>(std::size_t{1024U} * 1024U));
}

std::string python_pipe_contract_to_json(const PythonPipeContract& contract) {
    nlohmann::json j = contract;
    return j.dump();
}

Result<PythonPipeContract> python_pipe_contract_from_json(std::string_view json_text) {
    const auto parsed = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (parsed.is_discarded()) {
        return Result<PythonPipeContract>::Error(python_error(
            ErrorCode::kJsonSyntax,
            "PythonPipeContract JSON is malformed",
            "pipe_contract",
            "Provide a valid JSON object for PythonPipeContract."));
    }
    try {
        auto contract = parsed.get<PythonPipeContract>();
        auto status = validate_python_pipe_contract(contract);
        if (!status.ok()) return Result<PythonPipeContract>::Error(std::move(status));
        return Result<PythonPipeContract>::Ok(std::move(contract));
    } catch (const std::exception& e) {
        return Result<PythonPipeContract>::Error(python_error(
            ErrorCode::kParseError,
            std::string("PythonPipeContract JSON cannot be decoded: ") + e.what(),
            "pipe_contract",
            "Check PythonPipeContract field types."));
    }
}

Status validate_python_data_ref(const PythonDataRef& ref,
                                const PythonWorkerSpec& spec,
                                std::string_view field_path) {
    auto status = validate_data_ref_basic(ref, field_path);
    if (!status.ok()) return status;
    if (ref.encoding == "json") return Status::Ok();

    if (ref.path.empty()) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python artifact path is empty",
                            owned(field_path) + ".path",
                            "Provide a file path for artifact-backed DataRef values.");
    }
    if (path_has_nul(ref.path)) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python artifact path contains a NUL byte",
                            owned(field_path) + ".path",
                            "Remove embedded NUL bytes from artifact paths.");
    }
    if (ref.dtype.empty()) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python artifact dtype is empty",
                            owned(field_path) + ".dtype",
                            "Carry dtype metadata for file-backed scientific arrays.");
    }
    if (ref.shape.empty()) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python artifact shape is empty",
                            owned(field_path) + ".shape",
                            "Carry shape metadata for file-backed scientific arrays.");
    }
    if (!spec.allow_path_traversal &&
        (ref.path.is_absolute() || path_has_parent_ref(ref.path))) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python artifact path escapes the staging directory",
                            owned(field_path) + ".path",
                            "Use a relative artifact path or explicitly allow traversal for trusted tests.");
    }

    auto candidate = ref.path.is_absolute() ? ref.path : spec.staging_root / ref.path;
    std::vector<std::filesystem::path> roots = spec.allowed_artifact_roots;
    if (!spec.staging_root.empty()) roots.push_back(spec.staging_root);
    if (!spec.allow_path_traversal && roots.empty()) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python artifact roots are not configured",
                            "allowed_artifact_roots",
                            "Set staging_root or allowed_artifact_roots before accepting file-backed DataRef values.");
    }
    if (!roots.empty()) {
        const bool allowed = std::any_of(roots.begin(), roots.end(), [&](const auto& root) {
            return path_inside_root(candidate, root);
        });
        if (!allowed) {
            return python_error(ErrorCode::kInvalidArgument,
                                "Python artifact path is outside allowed roots",
                                owned(field_path) + ".path",
                                "Place artifacts under staging_root or an allowed_artifact_roots entry.");
        }
    }

    std::error_code ec;
    if (!std::filesystem::exists(candidate, ec) ||
        !std::filesystem::is_regular_file(candidate, ec)) {
        return python_error(ErrorCode::kFileNotFound,
                            "Python artifact file does not exist",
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
    spec.max_stdout_bytes = j.value("max_stdout_bytes", static_cast<std::size_t>(std::size_t{1024U} * 1024U));
    spec.max_stderr_bytes = j.value("max_stderr_bytes", static_cast<std::size_t>(std::size_t{64U} * 1024U));
    spec.max_message_bytes = j.value("max_message_bytes", static_cast<std::size_t>(std::size_t{1024U} * 1024U));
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
    const auto parsed = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (parsed.is_discarded()) {
        return Result<PythonWorkerSpec>::Error(python_error(
            ErrorCode::kJsonSyntax,
            "PythonWorkerSpec JSON is malformed",
            "python_worker_spec",
            "Provide a valid JSON object for PythonWorkerSpec."));
    }
    try {
        auto spec = parsed.get<PythonWorkerSpec>();
        auto status = validate_python_worker_spec(spec);
        if (!status.ok()) return Result<PythonWorkerSpec>::Error(std::move(status));
        return Result<PythonWorkerSpec>::Ok(std::move(spec));
    } catch (const std::exception& e) {
        return Result<PythonWorkerSpec>::Error(python_error(
            ErrorCode::kParseError,
            std::string("PythonWorkerSpec JSON cannot be decoded: ") + e.what(),
            "python_worker_spec",
            "Check PythonWorkerSpec field types."));
    }
}

Result<std::string> python_worker_request_to_json(const PythonWorkerRequest& request) {
    auto status = validate_protocol(request.protocol, "protocol");
    if (!status.ok()) return Result<std::string>::Error(std::move(status));
    if (request.kind != "run") {
        return Result<std::string>::Error(python_error(
            ErrorCode::kInvalidArgument,
            "PythonWorkerRequest kind must be run",
            "kind",
            "Use kind=run for worker execution requests."));
    }
    if (request.request_id.empty() || request.node_id.empty()) {
        return Result<std::string>::Error(python_error(
            ErrorCode::kInvalidArgument,
            "PythonWorkerRequest missing required ids",
            "request_id",
            "Provide request_id and node_id."));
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
    return Result<std::string>::Ok(j.dump());
}

Result<PythonWorkerRequest> python_worker_request_from_json(std::string_view json_text) {
    const auto parsed = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (parsed.is_discarded()) {
        return Result<PythonWorkerRequest>::Error(python_error(
            ErrorCode::kJsonSyntax,
            "PythonWorkerRequest JSON is malformed",
            "python_worker_request",
            "Provide one NDJSON request object per line."));
    }
    if (!parsed.is_object()) {
        return Result<PythonWorkerRequest>::Error(python_error(
            ErrorCode::kTypeMismatch,
            "PythonWorkerRequest must be a JSON object",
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
            return Result<PythonWorkerRequest>::Error(python_error(
                ErrorCode::kInvalidArgument,
                "PythonWorkerRequest kind must be run",
                "kind",
                "Use kind=run for worker execution requests."));
        }
        request.request_id = parsed.value("request_id", "");
        request.node_id = parsed.value("node_id", "");
        request.manifest_node_id = parsed.value("manifest_node_id", "");
        request.adapter_id = parsed.value("adapter_id", "");
        if (request.request_id.empty() || request.node_id.empty()) {
            return Result<PythonWorkerRequest>::Error(python_error(
                ErrorCode::kFieldMissing,
                "PythonWorkerRequest missing required ids",
                "request_id",
                "Provide request_id and node_id."));
        }
        if (parsed.contains("inputs") && parsed.at("inputs").is_object()) {
            for (const auto& [pin_id, value] : parsed.at("inputs").items()) {
                auto ref = data_ref_from_json_checked(value, "inputs." + pin_id);
                if (ref.is_error()) return Result<PythonWorkerRequest>::Error(ref.status());
                auto ref_status = validate_data_ref_basic(ref.value(), "inputs." + pin_id);
                if (!ref_status.ok()) return Result<PythonWorkerRequest>::Error(std::move(ref_status));
                request.inputs.emplace(pin_id, std::move(ref).value());
            }
        }
    } catch (const std::exception& e) {
        return Result<PythonWorkerRequest>::Error(python_error(
            ErrorCode::kParseError,
            std::string("PythonWorkerRequest JSON cannot be decoded: ") + e.what(),
            "python_worker_request",
            "Check request field types."));
    }
    return Result<PythonWorkerRequest>::Ok(std::move(request));
}

Result<std::string> python_worker_response_to_json(const PythonWorkerResponse& response) {
    auto status = validate_protocol(response.protocol, "protocol");
    if (!status.ok()) return Result<std::string>::Error(std::move(status));
    if (response.kind != "result") {
        return Result<std::string>::Error(python_error(
            ErrorCode::kInvalidArgument,
            "PythonWorkerResponse kind must be result",
            "kind",
            "Use kind=result for worker responses."));
    }
    if (response.request_id.empty()) {
        return Result<std::string>::Error(python_error(
            ErrorCode::kInvalidArgument,
            "PythonWorkerResponse request_id is empty",
            "request_id",
            "Echo the request_id from the worker request."));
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
        {"protocol", response.protocol},
        {"kind", response.kind},
        {"request_id", response.request_id},
        {"ok", response.ok},
        {"outputs", std::move(outputs)},
        {"diagnostics", std::move(diagnostics)},
    };
    return Result<std::string>::Ok(j.dump());
}

Result<PythonWorkerResponse> python_worker_response_from_json(std::string_view json_text) {
    const auto parsed = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (parsed.is_discarded()) {
        return Result<PythonWorkerResponse>::Error(python_error(
            ErrorCode::kJsonSyntax,
            "PythonWorkerResponse JSON is malformed",
            "python_worker_response",
            "Worker must emit exactly one valid NDJSON response line."));
    }
    if (!parsed.is_object()) {
        return Result<PythonWorkerResponse>::Error(python_error(
            ErrorCode::kTypeMismatch,
            "PythonWorkerResponse must be a JSON object",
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
                ErrorCode::kInvalidArgument,
                "PythonWorkerResponse kind must be result",
                "kind",
                "Use kind=result for worker responses."));
        }
        response.request_id = parsed.value("request_id", "");
        response.ok = parsed.value("ok", false);
        if (response.request_id.empty()) {
            return Result<PythonWorkerResponse>::Error(python_error(
                ErrorCode::kFieldMissing,
                "PythonWorkerResponse request_id is empty",
                "request_id",
                "Echo the request_id from the worker request."));
        }
        if (parsed.contains("outputs") && parsed.at("outputs").is_object()) {
            for (const auto& [pin_id, value] : parsed.at("outputs").items()) {
                auto ref = data_ref_from_json_checked(value, "outputs." + pin_id);
                if (ref.is_error()) return Result<PythonWorkerResponse>::Error(ref.status());
                auto ref_status = validate_data_ref_basic(ref.value(), "outputs." + pin_id);
                if (!ref_status.ok()) return Result<PythonWorkerResponse>::Error(std::move(ref_status));
                response.outputs.emplace(pin_id, std::move(ref).value());
            }
        }
        if (parsed.contains("diagnostics") && parsed.at("diagnostics").is_array()) {
            for (const auto& diagnostic : parsed.at("diagnostics")) {
                response.diagnostics.push_back(diagnostic_from_json(diagnostic));
            }
        }
    } catch (const std::exception& e) {
        return Result<PythonWorkerResponse>::Error(python_error(
            ErrorCode::kParseError,
            std::string("PythonWorkerResponse JSON cannot be decoded: ") + e.what(),
            "python_worker_response",
            "Check response field types."));
    }
    return Result<PythonWorkerResponse>::Ok(std::move(response));
}

PythonProcessResult PythonProcess::run(const PythonWorkerSpec& spec,
                                       const PythonWorkerRequest& request) const {
    PythonProcessResult result;
    if (request.cancellation.is_cancelled()) {
        result.status = python_error(ErrorCode::kCancelled, "Python worker cancelled before launch",
            "cancellation", "Start a new run to execute this worker.");
        return result;
    }
    auto status = validate_python_worker_spec(spec);
    if (!status.ok()) {
        result.status = std::move(status);
        return result;
    }
    auto resolved_environment_result = PythonEnvResolver{}.resolve_worker_environment(spec);
    if (resolved_environment_result.is_error()) {
        result.status = resolved_environment_result.status();
        return result;
    }
    auto resolved_environment = std::move(resolved_environment_result).value();

    const auto execution_deadline = std::chrono::steady_clock::now() + spec.timeout;
    const auto pipe_contract = effective_pipe_contract(spec);
    auto request_json = python_worker_request_to_json(request);
    if (request_json.is_error()) {
        result.status = request_json.status();
        return result;
    }
    if (request_json.value().size() > pipe_contract.max_message_bytes) {
        result.status = python_error(ErrorCode::kResourceExhausted,
                                     "PythonWorkerRequest exceeds max_message_bytes",
                                     "pipe_contract.max_message_bytes",
                                     "Reduce request payload size or raise max_message_bytes.");
        return result;
    }

    std::error_code ec;
    const auto working_directory = spec.staging_root.empty() ? std::filesystem::temp_directory_path()
                                                            : spec.staging_root;
    std::filesystem::create_directories(working_directory, ec);
    if (ec || !std::filesystem::is_directory(working_directory, ec)) {
        result.status = python_error(ErrorCode::kIoError,
                                     "failed to create Python worker staging root",
                                     "staging_root",
                                     "Check staging_root permissions or choose another directory.");
        return result;
    }

    const auto stdin_payload = request_json.value() + '\n';

    process::ProcessWorkerPermit worker_permit;
    if (request.worker_budget) {
        auto permit = request.worker_budget->acquire(request.budget_owner, execution_deadline,
                                                     request.cancellation);
        if (permit.is_error()) { result.status = permit.status(); return result; }
        worker_permit = std::move(permit).value();
    }

#ifdef _WIN32
    SECURITY_ATTRIBUTES security_attributes;
    security_attributes.nLength = sizeof(SECURITY_ATTRIBUTES);
    security_attributes.lpSecurityDescriptor = nullptr;
    security_attributes.bInheritHandle = TRUE;

    HANDLE stdin_read_raw = nullptr;
    HANDLE stdin_write_raw = nullptr;
    HANDLE stdout_read_raw = nullptr;
    HANDLE stdout_write_raw = nullptr;
    HANDLE stderr_read_raw = nullptr;
    HANDLE stderr_write_raw = nullptr;
    if (!CreatePipe(&stdin_read_raw, &stdin_write_raw, &security_attributes, 0) ||
        !CreatePipe(&stdout_read_raw, &stdout_write_raw, &security_attributes, 0) ||
        !CreatePipe(&stderr_read_raw, &stderr_write_raw, &security_attributes, 0)) {
        if (stdin_read_raw != nullptr) CloseHandle(stdin_read_raw);
        if (stdin_write_raw != nullptr) CloseHandle(stdin_write_raw);
        if (stdout_read_raw != nullptr) CloseHandle(stdout_read_raw);
        if (stdout_write_raw != nullptr) CloseHandle(stdout_write_raw);
        if (stderr_read_raw != nullptr) CloseHandle(stderr_read_raw);
        if (stderr_write_raw != nullptr) CloseHandle(stderr_write_raw);
        result.status = python_error(ErrorCode::kIoError,
                                     "failed to create Python worker stdio pipes",
                                     "stdio",
                                     "Check operating system pipe resources.");
        return result;
    }

    UniqueHandle stdin_read(stdin_read_raw);
    UniqueHandle stdin_write(stdin_write_raw);
    UniqueHandle stdout_read(stdout_read_raw);
    UniqueHandle stdout_write(stdout_write_raw);
    UniqueHandle stderr_read(stderr_read_raw);
    UniqueHandle stderr_write(stderr_write_raw);
    SetHandleInformation(stdin_write.get(), HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stdout_read.get(), HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stderr_read.get(), HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOEXA startup_info{};
    startup_info.StartupInfo.cb = sizeof(STARTUPINFOEXA);
    startup_info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup_info.StartupInfo.hStdInput = stdin_read.get();
    startup_info.StartupInfo.hStdOutput = stdout_write.get();
    startup_info.StartupInfo.hStdError = stderr_write.get();

    process::detail::InheritedHandles inherited({stdin_read.get(), stdout_write.get(), stderr_write.get()});
    if (!inherited.valid()) {
        result.status = python_error(ErrorCode::kIoError,
            "failed to restrict Python worker handle inheritance", "stdio",
            "Check Windows process attribute support and handle permissions.");
        return result;
    }
    startup_info.lpAttributeList = inherited.get();
    PROCESS_INFORMATION process_info{};
    auto command_line = build_windows_command_line(resolved_environment.python_executable, spec);
    std::vector<char> command_buffer(command_line.begin(), command_line.end());
    command_buffer.push_back('\0');
    auto environment_block = build_windows_environment_block(resolved_environment.environment);
    std::string executable = resolved_environment.python_executable.string();
    std::string working_directory_text = working_directory.string();

    const BOOL created = CreateProcessA(executable.c_str(),
                                        command_buffer.data(),
                                        nullptr,
                                        nullptr,
                                        TRUE,
                                        CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                                        environment_block.empty() ? nullptr : environment_block.data(),
                                        working_directory_text.c_str(),
                                        &startup_info.StartupInfo,
                                        &process_info);
    stdin_read.reset();
    stdout_write.reset();
    stderr_write.reset();
    if (!created) {
        result.status = python_error(ErrorCode::kIoError,
                                     "failed to launch Python worker process",
                                     "python_executable",
                                     "Check interpreter path, script path, and permissions.");
        return result;
    }

    UniqueHandle process_handle(process_info.hProcess);
    UniqueHandle thread_handle(process_info.hThread);
    process::detail::ProcessJob process_job;
    if (!process_job.bind_and_resume(process_handle.get(), thread_handle.get())) {
        result.status = python_error(ErrorCode::kIoError,
            "failed to isolate Python worker process tree", "process_tree",
            "Check Job Object permissions and nesting restrictions.");
        return result;
    }

    std::atomic<bool> stop_readers{false};
    std::thread stdout_thread(read_windows_pipe,
                              stdout_read.get(),
                              spec.max_stdout_bytes,
                              std::ref(result.stdout_text),
                              std::ref(result.stdout_truncated), std::cref(stop_readers));
    std::thread stderr_thread(read_windows_pipe,
                              stderr_read.get(),
                              spec.max_stderr_bytes,
                              std::ref(result.stderr_text),
                              std::ref(result.stderr_truncated), std::cref(stop_readers));
    std::thread stdin_thread([&] {
        (void)write_windows_pipe(stdin_write.get(), stdin_payload);
        stdin_write.reset();
    });

    const auto deadline = execution_deadline;
    DWORD wait_result = WAIT_TIMEOUT;
    while (!request.cancellation.is_cancelled() && std::chrono::steady_clock::now() < deadline) {
        wait_result = WaitForSingleObject(process_handle.get(), 10U);
        if (wait_result != WAIT_TIMEOUT) break;
    }
    if (wait_result == WAIT_TIMEOUT) {
        result.timed_out = !request.cancellation.is_cancelled();
        (void)process_job.terminate(process_handle.get());
    } else if (wait_result != WAIT_OBJECT_0) {
        (void)process_job.terminate(process_handle.get());
        result.status = python_error(ErrorCode::kIoError,
                                     "failed while waiting for Python worker process",
                                     "process",
                                     "Retry the worker or inspect the operating system process state.");
    }

    DWORD exit_code = 0;
    if (GetExitCodeProcess(process_handle.get(), &exit_code)) {
        result.exit_code = static_cast<int>(exit_code);
    }
    if (!process_job.terminate(process_handle.get())) {
        worker_permit.mark_cleanup_failed();
        result.status = python_error(ErrorCode::kIoError,
            "Python worker process tree cleanup failed", "process_tree",
            "Inspect owned process tree and operating system diagnostics.");
    }
    if (stdin_thread.joinable()) stdin_thread.join();
    stdin_write.reset();
    stop_readers.store(true);
    if (stdout_thread.joinable()) stdout_thread.join();
    if (stderr_thread.joinable()) stderr_thread.join();
    stdout_read.reset();
    stderr_read.reset();
#else
    int stdin_pipe[2] = {-1, -1};
    int stdout_pipe[2] = {-1, -1};
    int stderr_pipe[2] = {-1, -1};
    if (process::detail::create_pipe(stdin_pipe) != 0 || process::detail::create_pipe(stdout_pipe) != 0 || process::detail::create_pipe(stderr_pipe) != 0) {
        if (stdin_pipe[0] >= 0) ::close(stdin_pipe[0]);
        if (stdin_pipe[1] >= 0) ::close(stdin_pipe[1]);
        if (stdout_pipe[0] >= 0) ::close(stdout_pipe[0]);
        if (stdout_pipe[1] >= 0) ::close(stdout_pipe[1]);
        if (stderr_pipe[0] >= 0) ::close(stderr_pipe[0]);
        if (stderr_pipe[1] >= 0) ::close(stderr_pipe[1]);
        result.status = python_error(ErrorCode::kIoError,
                                     "failed to create Python worker stdio pipes",
                                     "stdio",
                                     "Check operating system pipe resources.");
        return result;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(stdin_pipe[0]);
        ::close(stdin_pipe[1]);
        ::close(stdout_pipe[0]);
        ::close(stdout_pipe[1]);
        ::close(stderr_pipe[0]);
        ::close(stderr_pipe[1]);
        result.status = python_error(ErrorCode::kIoError,
                                     "failed to launch Python worker process",
                                     "python_executable",
                                     "Check interpreter path, script path, and permissions.");
        return result;
    }
    if (pid == 0) {
        if (!process::detail::isolate_child()) _exit(126);
        if (::dup2(stdin_pipe[0], STDIN_FILENO) < 0 ||
            ::dup2(stdout_pipe[1], STDOUT_FILENO) < 0 ||
            ::dup2(stderr_pipe[1], STDERR_FILENO) < 0) _exit(126);
        ::close(stdin_pipe[0]);
        ::close(stdin_pipe[1]);
        ::close(stdout_pipe[0]);
        ::close(stdout_pipe[1]);
        ::close(stderr_pipe[0]);
        ::close(stderr_pipe[1]);
        if (::chdir(working_directory.c_str()) != 0) _exit(126);

        std::vector<std::string> owned_args;
        owned_args.reserve(spec.arguments.size() + 2U);
        owned_args.push_back(resolved_environment.python_executable.string());
        owned_args.push_back(spec.worker_script.string());
        owned_args.insert(owned_args.end(), spec.arguments.begin(), spec.arguments.end());
        std::vector<char*> argv;
        argv.reserve(owned_args.size() + 1U);
        for (auto& arg : owned_args) argv.push_back(arg.data());
        argv.push_back(nullptr);

        auto owned_env = build_posix_environment(resolved_environment.environment);
        std::vector<char*> envp;
        envp.reserve(owned_env.size() + 1U);
        for (auto& entry : owned_env) envp.push_back(entry.data());
        envp.push_back(nullptr);

        ::execve(resolved_environment.python_executable.c_str(), argv.data(), envp.data());
        _exit(127);
    }

    if (!process::detail::bind_child(pid)) (void)::kill(pid, SIGKILL);
    ::close(stdin_pipe[0]);
    ::close(stdout_pipe[1]);
    ::close(stderr_pipe[1]);
    std::atomic<bool> stop_readers{false};
    std::thread stdout_thread(read_posix_fd,
                              stdout_pipe[0],
                              spec.max_stdout_bytes,
                              std::ref(result.stdout_text),
                              std::ref(result.stdout_truncated), std::cref(stop_readers));
    std::thread stderr_thread(read_posix_fd,
                              stderr_pipe[0],
                              spec.max_stderr_bytes,
                              std::ref(result.stderr_text),
                              std::ref(result.stderr_truncated), std::cref(stop_readers));
    const auto deadline = execution_deadline;
    (void)process::detail::write_pipe(stdin_pipe[1], stdin_payload, deadline, request.cancellation);
    ::close(stdin_pipe[1]);

    int child_status = 0;
    while (true) {
        const pid_t waited = ::waitpid(pid, &child_status, WNOHANG);
        if (waited == pid) break;
        if (waited < 0 && errno == EINTR) continue;
        if (waited < 0) {
            result.status = python_error(ErrorCode::kIoError,
                                         "failed while waiting for Python worker process",
                                         "process",
                                         "Retry the worker or inspect the operating system process state.");
            break;
        }
        if (request.cancellation.is_cancelled() || std::chrono::steady_clock::now() >= deadline) {
            result.timed_out = !request.cancellation.is_cancelled();
            (void)process::detail::terminate_tree(pid);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!process::detail::terminate_tree(pid) || !process::detail::reap_child(pid, child_status)) {
        worker_permit.mark_cleanup_failed();
        result.status = python_error(ErrorCode::kIoError,
            "Python worker process tree cleanup failed", "process_tree",
            "Inspect owned process tree and operating system diagnostics.");
    }
    stop_readers.store(true);
    if (WIFEXITED(child_status)) {
        result.exit_code = WEXITSTATUS(child_status);
    } else if (WIFSIGNALED(child_status)) {
        result.exit_code = 128 + WTERMSIG(child_status);
    }
    if (stdout_thread.joinable()) stdout_thread.join();
    if (stderr_thread.joinable()) stderr_thread.join();
#endif

    if (!result.status.ok()) return result;
    if (request.cancellation.is_cancelled()) {
        result.status = python_error(ErrorCode::kCancelled, "Python worker execution cancelled",
            "cancellation", "The owned process tree has been stopped.");
        return result;
    }
    if (result.timed_out) {
        result.status = python_error(ErrorCode::kTimeout,
                                     "Python worker process timed out",
                                     "timeout",
                                     "Increase timeout or make the worker observe cancellation sooner.");
        return result;
    }
    if (result.exit_code != 0) {
        result.status = python_error(
            ErrorCode::kPluginError,
            "Python worker process exited with code " + std::to_string(result.exit_code) +
                (result.stderr_text.empty() ? std::string{} : ": " + result.stderr_text),
            "exit_code",
            "Inspect stderr and the Python worker contract.");
        return result;
    }
    if (result.stdout_truncated || result.stdout_text.size() > pipe_contract.max_message_bytes) {
        result.status = python_error(ErrorCode::kResourceExhausted,
                                     "Python worker stdout exceeds protocol limit",
                                     "pipe_contract.max_message_bytes",
                                     "Emit one compact NDJSON response or raise max_message_bytes.");
        return result;
    }

    const auto response_line = first_non_empty_line(result.stdout_text);
    if (response_line.empty()) {
        result.status = python_error(ErrorCode::kJsonSyntax,
                                     "Python worker emitted no response",
                                     "stdout",
                                     "Emit exactly one NDJSON response line to stdout.");
        return result;
    }
    auto response = python_worker_response_from_json(response_line);
    if (response.is_error()) {
        result.status = response.status();
        return result;
    }
    if (response.value().request_id != request.request_id) {
        result.status = python_error(ErrorCode::kInvalidArgument,
                                     "Python worker response request_id mismatch",
                                     "request_id",
                                     "Echo the request_id from the request exactly.");
        return result;
    }
    result.response = std::move(response).value();
    result.status = Status::Ok();
    return result;
}

Status install_python_worker_node_executor(runtime::NodeExecutorRegistry& registry,
                                           PythonWorkerOptions options) {
    if (options.default_manifest_node_id.empty()) {
        return python_error(ErrorCode::kInvalidArgument,
                            "default Python manifest node id is empty",
                            "default_manifest_node_id",
                            "Provide the manifest_node_id used by Python worker nodes.");
    }

    auto executor_options = std::make_shared<PythonWorkerOptions>(std::move(options));
    auto executor = [executor_options](const compiler::PlanNode& node,
                                       runtime::RunContext& context) {
        auto spec = spec_for_node(*executor_options, node);
        if (!spec.has_value()) {
            auto status = python_error(ErrorCode::kInvalidArgument,
                                       "no PythonWorkerSpec registered for Python worker node",
                                       "python_worker_spec",
                                       "Register a PythonWorkerSpec by node_id or manifest_node_id.");
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        auto spec_status = validate_python_worker_spec(*spec);
        if (!spec_status.ok()) {
            emit_python_diagnostic(context, node, spec_status);
            throw std::runtime_error(spec_status.message());
        }

        auto resolved_environment = PythonEnvResolver{}.resolve_worker_environment(*spec);
        if (resolved_environment.is_error()) {
            auto status = resolved_environment.status();
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }
        auto effective_cache_identity = python_worker_effective_cache_identity(*spec);
        if (effective_cache_identity.is_error()) {
            auto status = effective_cache_identity.status();
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }
        context.merge_node_provenance_attributes(
            node.node_id,
            python_node_provenance_attributes(*spec,
                                              resolved_environment.value(),
                                              effective_cache_identity.value()));

        const auto* output = find_output_pin(node, spec->output_pin_id);
        if (output == nullptr) {
            auto status = python_error(ErrorCode::kInvalidArgument,
                                       "Python worker output pin is not declared by the plan node",
                                       "output_pin_id",
                                       "Declare PythonWorkerSpec output_pin_id on the ExecutionPlan node.");
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        const bool cache_identity_matches =
            node.adapter_id == spec->cache_identity ||
            node.adapter_id == effective_cache_identity.value();
        if (executor_options->require_cache_identity &&
            (spec->cache_identity.empty() || !cache_identity_matches)) {
            auto status = python_error(
                ErrorCode::kInvalidArgument,
                "Python worker cache_identity must match PlanNode adapter_id",
                "adapter_id",
                "Use python_worker_effective_cache_identity(spec) or another stable worker spec digest in PlanNode::adapter_id so Runtime cache keys change when the external worker contract changes.");
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        auto input = python_input_for_node(*executor_options, node, context);
        if (input.is_error()) {
            auto status = input.status();
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        auto input_status = validate_python_data_ref(input.value(), *spec, "inputs." + owned(kPythonInputPinId));
        if (!input_status.ok()) {
            emit_python_diagnostic(context, node, input_status);
            throw std::runtime_error(input_status.message());
        }

        PythonWorkerRequest request;
        request.cancellation = context.cancellation_token();
        request.worker_budget = executor_options->worker_budget;
        request.budget_owner = executor_options->budget_owner;
        request.request_id = context.run_id() + ":" + node.node_id;
        request.node_id = node.node_id;
        request.manifest_node_id = node.manifest_node_id;
        request.adapter_id = node.adapter_id;
        const auto input_pin_id = node.inputs.empty() ? owned(kPythonInputPinId)
                                                      : node.inputs.front().pin_id;
        auto input_ref = std::move(input).value();
        request.inputs.emplace(input_pin_id, std::move(input_ref));

        PythonProcess process;
        auto result = process.run(*spec, request);
        if (!result.ok()) {
            emit_python_diagnostic(context, node, result.status);
            throw std::runtime_error(result.status.message());
        }
        if (!result.response.ok) {
            if (!result.response.diagnostics.empty()) {
                emit_worker_diagnostics(context, node, result.response.diagnostics);
            } else {
                auto status = python_error(ErrorCode::kPluginError,
                                           "Python worker returned ok=false",
                                           "response.ok",
                                           "Inspect worker diagnostics and implementation.");
                emit_python_diagnostic(context, node, status);
            }
            throw std::runtime_error("Python worker returned ok=false");
        }
        const auto output_it = result.response.outputs.find(spec->output_pin_id);
        if (output_it == result.response.outputs.end()) {
            auto status = python_error(ErrorCode::kInvalidArgument,
                                       "Python worker response missing declared output pin",
                                       "outputs." + spec->output_pin_id,
                                       "Emit a DataRef for the declared output_pin_id.");
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }
        auto output_status = validate_python_data_ref(output_it->second, *spec,
                                                      "outputs." + spec->output_pin_id);
        if (!output_status.ok()) {
            emit_python_diagnostic(context, node, output_status);
            throw std::runtime_error(output_status.message());
        }
        if (output_it->second.schema_id != output->schema_id ||
            output_it->second.type_id != output->type_id ||
            output_it->second.contract_version != output->contract_version) {
            auto status = python_error(ErrorCode::kPinTypeMismatch,
                                       "Python worker output contract does not match plan output pin",
                                       "outputs." + spec->output_pin_id,
                                       "Emit schema_id, type_id, and contract_version matching the compiled plan.");
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        auto runtime_payload = runtime_payload_for_data_ref(output_it->second,
                                                            *spec,
                                                            node,
                                                            spec->output_pin_id,
                                                            effective_cache_identity.value(),
                                                            "outputs." + spec->output_pin_id);
        if (runtime_payload.is_error()) {
            auto status = runtime_payload.status();
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }
        context.merge_node_provenance_attributes(
            node.node_id,
            python_output_provenance_attributes(spec->output_pin_id, output_it->second));

        context.put_data(node.node_id,
                         output->pin_id,
                         output->schema_id,
                         output->type_id,
                         std::move(runtime_payload).value());
    };

    for (const auto& manifest_id : python_manifest_ids(*executor_options)) {
        if (!registry.register_executor(manifest_id, executor, concurrency::TaskKind::kIoBound)) {
            return python_error(ErrorCode::kInvalidArgument,
                                "Python executor manifest_node_id is already registered",
                                "manifest_node_id",
                                "Use a unique Python manifest_node_id per registry.");
        }
    }
    return Status::Ok();
}

}  // namespace openocean::python
