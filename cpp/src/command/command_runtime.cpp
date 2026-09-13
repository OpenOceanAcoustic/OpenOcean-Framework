#include "openocean/command/command_runtime.hpp"
#include "openocean/process/process_lifecycle.hpp"

#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/hashing/hash_builder.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace openocean::command {

namespace {

constexpr std::chrono::milliseconds kMaxTimeout{24LL * 60LL * 60LL * 1000LL};

[[nodiscard]] std::string owned(std::string_view value) {
    return std::string(value);
}

[[nodiscard]] plugin::NodeManifest command_node_manifest() {
    plugin::NodeManifest manifest;
    manifest.id = owned(kCommandExternalNodeId);
    manifest.display_name = "External Command";
    manifest.parameter_schemas = {owned(kCommandSpecSchemaId)};
    manifest.input_schemas = {owned(kCommandJsonSchemaId)};
    manifest.output_schemas = {owned(kCommandJsonSchemaId),
                               owned(kCommandArtifactSchemaId)};
    manifest.input_modes = {plugin::InputMode::kMemory, plugin::InputMode::kOfflineFile};
    manifest.streaming_modes = {plugin::StreamingMode::kNone};
    return manifest;
}

[[nodiscard]] schema::Field command_field(std::string name,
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

[[nodiscard]] types::PinType command_pin_type() {
    types::PinType type;
    type.id = owned(kCommandJsonTypeId);
    type.schema_id = owned(kCommandJsonSchemaId);
    type.contract_version = 1;
    return type;
}

[[nodiscard]] types::PinType command_artifact_pin_type() {
    types::PinType type;
    type.id = owned(kCommandArtifactTypeId);
    type.schema_id = owned(kCommandArtifactSchemaId);
    type.contract_version = 1;
    return type;
}

[[nodiscard]] Status command_error(ErrorCode code,
                                   std::string message,
                                   std::string field_path,
                                   std::string suggestion) {
    return Status::Error(code,
                         std::move(message),
                         "command",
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

[[nodiscard]] std::string random_suffix() {
    static constexpr std::array<char, 16> kHex{
        '0', '1', '2', '3', '4', '5', '6', '7',
        '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<int> dist(0, 15);
    std::string result(16, '0');
    for (auto& ch : result) {
        ch = kHex[static_cast<std::size_t>(dist(gen))];
    }
    return result;
}

[[nodiscard]] bool path_has_parent_ref(const std::filesystem::path& path) {
    return std::any_of(path.begin(), path.end(), [](const std::filesystem::path& part) {
        return part == "..";
    });
}

[[nodiscard]] Result<std::filesystem::path> checked_child_path(
    const std::filesystem::path& base,
    const std::string& child,
    bool allow_path_traversal,
    std::string field_path) {
    if (child.empty()) {
        return Result<std::filesystem::path>::Error(command_error(
            ErrorCode::kInvalidArgument,
            "command file name is empty",
            std::move(field_path),
            "Provide a relative file name inside the staging directory."));
    }
    if (contains_nul(child)) {
        return Result<std::filesystem::path>::Error(command_error(
            ErrorCode::kInvalidArgument,
            "command file name contains a NUL byte",
            std::move(field_path),
            "Remove embedded NUL bytes from command file names."));
    }

    const std::filesystem::path child_path(child);
    if (!allow_path_traversal && (child_path.is_absolute() || path_has_parent_ref(child_path))) {
        return Result<std::filesystem::path>::Error(command_error(
            ErrorCode::kInvalidArgument,
            "command file path escapes the staging directory",
            std::move(field_path),
            "Use a simple relative file name or explicitly enable path traversal for trusted tests."));
    }
    return Result<std::filesystem::path>::Ok((base / child_path).lexically_normal());
}

[[nodiscard]] Result<std::string> read_text_file_limited(const std::filesystem::path& path,
                                                         std::size_t max_bytes,
                                                         bool& truncated) {
    truncated = false;
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return Result<std::string>::Error(command_error(
            ErrorCode::kIoError,
            "failed to open captured process stream",
            path.string(),
            "Check staging directory permissions."));
    }

    std::string data;
    data.resize(max_bytes + 1U);
    input.read(data.data(), static_cast<std::streamsize>(data.size()));
    const auto count = input.gcount();
    data.resize(static_cast<std::size_t>(std::max<std::streamsize>(0, count)));
    if (data.size() > max_bytes) {
        data.resize(max_bytes);
        truncated = true;
    }
    return Result<std::string>::Ok(std::move(data));
}

[[nodiscard]] Result<DataPayload> read_binary_file_limited(const std::filesystem::path& path,
                                                           std::size_t max_bytes) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return Result<DataPayload>::Error(command_error(
            ErrorCode::kFileNotFound,
            "command output file is missing",
            "output_file",
            "Ensure the command writes the declared output file."));
    }
    const auto file_size = std::filesystem::file_size(path, ec);
    if (ec) {
        return Result<DataPayload>::Error(command_error(
            ErrorCode::kIoError,
            "failed to stat command output file",
            "output_file",
            "Check staging directory permissions."));
    }
    if (file_size > max_bytes) {
        return Result<DataPayload>::Error(command_error(
            ErrorCode::kResourceExhausted,
            "command output exceeds max_output_bytes",
            "max_output_bytes",
            "Reduce command output size or raise CommandSpec::max_output_bytes."));
    }

    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return Result<DataPayload>::Error(command_error(
            ErrorCode::kIoError,
            "failed to open command output file",
            "output_file",
            "Check staging directory permissions."));
    }
    return Result<DataPayload>::Ok(DataPayload(std::istreambuf_iterator<char>(input),
                                               std::istreambuf_iterator<char>()));
}

[[nodiscard]] Result<std::uint64_t> checked_regular_file_size(
    const std::filesystem::path& path,
    std::size_t max_bytes,
    std::string field_path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return Result<std::uint64_t>::Error(command_error(
            ErrorCode::kFileNotFound,
            "command output file is missing",
            std::move(field_path),
            "Ensure the command writes the declared output file."));
    }
    if (!std::filesystem::is_regular_file(path, ec)) {
        return Result<std::uint64_t>::Error(command_error(
            ErrorCode::kInvalidArgument,
            "command output path is not a regular file",
            std::move(field_path),
            "Write artifact output to a regular file."));
    }
    const auto file_size = std::filesystem::file_size(path, ec);
    if (ec) {
        return Result<std::uint64_t>::Error(command_error(
            ErrorCode::kIoError,
            "failed to stat command output file",
            std::move(field_path),
            "Check staging directory permissions."));
    }
    if (file_size == 0U) {
        return Result<std::uint64_t>::Error(command_error(
            ErrorCode::kInvalidArgument,
            "command artifact output file is empty",
            std::move(field_path),
            "Write a non-empty artifact before publishing a descriptor."));
    }
    if (file_size > max_bytes) {
        return Result<std::uint64_t>::Error(command_error(
            ErrorCode::kResourceExhausted,
            "command output exceeds max_output_bytes",
            "max_output_bytes",
            "Reduce command output size or raise CommandSpec::max_output_bytes."));
    }
    return Result<std::uint64_t>::Ok(static_cast<std::uint64_t>(file_size));
}

[[nodiscard]] Result<std::string> file_digest(const std::filesystem::path& path,
                                              std::string field_path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return Result<std::string>::Error(command_error(
            ErrorCode::kIoError,
            "failed to open command artifact for digest",
            std::move(field_path),
            "Check artifact file permissions."));
    }

    hashing::HashBuilder builder;
    std::array<char, std::size_t{64} * 1024> buffer{};
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto read_count = input.gcount();
        if (read_count > 0) {
            builder.update(buffer.data(), static_cast<std::size_t>(read_count));
        }
    }
    if (input.bad()) {
        return Result<std::string>::Error(command_error(
            ErrorCode::kIoError,
            "failed to read command artifact for digest",
            std::move(field_path),
            "Check artifact file permissions and retry."));
    }
    return Result<std::string>::Ok("openocean-fp256:" + builder.finalize().to_hex());
}

[[nodiscard]] Status write_binary_file(const std::filesystem::path& path,
                                        const DataPayload& payload) noexcept {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        return command_error(ErrorCode::kIoError,
                             "failed to create command input file",
                             "input_file",
                             "Check staging directory permissions.");
    }
    if (!payload.empty()) {
        output.write(reinterpret_cast<const char*>(payload.data()),
                     static_cast<std::streamsize>(payload.size()));
    }
    if (!output) {
        return command_error(ErrorCode::kIoError,
                             "failed to write command input file",
                             "input_file",
                             "Check staging directory permissions.");
    }
    return Status::Ok();
}

[[nodiscard]] std::string replace_all(std::string value,
                                      std::string_view token,
                                      const std::string& replacement) {
    std::size_t pos = 0;
    while ((pos = value.find(token.data(), pos, token.size())) != std::string::npos) {
        value.replace(pos, token.size(), replacement);
        pos += replacement.size();
    }
    return value;
}

[[nodiscard]] Result<std::vector<std::string>> expand_arguments(
    const std::vector<std::string>& arguments,
    const StagingArea& area,
    const DataPayload& payload) {
    const auto payload_json = nlohmann::json::parse(
        std::string(payload.begin(), payload.end()), nullptr, false);
    std::vector<std::string> expanded;
    expanded.reserve(arguments.size());
    for (auto arg : arguments) {
        arg = replace_all(std::move(arg), "{input}", area.input_path.string());
        arg = replace_all(std::move(arg), "{output}", area.output_path.string());
        arg = replace_all(std::move(arg), "{staging}", area.directory.string());
        std::size_t token = 0;
        while ((token = arg.find("{payload.", token)) != std::string::npos) {
            const auto end = arg.find('}', token);
            if (end == std::string::npos) {
                return Result<std::vector<std::string>>::Error(command_error(
                    ErrorCode::kInvalidArgument, "unterminated payload argument token",
                    "arguments", "Use {payload.field.path} tokens."));
            }
            const auto path = arg.substr(token + 9U, end - token - 9U);
            const nlohmann::json* value = &payload_json;
            std::size_t begin = 0;
            while (value != nullptr && begin <= path.size()) {
                const auto dot = path.find('.', begin);
                const auto part = path.substr(begin, dot == std::string::npos ? path.size() - begin : dot - begin);
                if (part.empty() || !value->is_object() || !value->contains(part)) value = nullptr;
                else value = &value->at(part);
                if (dot == std::string::npos) break;
                begin = dot + 1U;
            }
            if (value == nullptr || !(value->is_string() || value->is_number() ||
                                      value->is_boolean() || value->is_null())) {
                return Result<std::vector<std::string>>::Error(command_error(
                    ErrorCode::kInvalidArgument,
                    "payload argument token must reference a scalar field",
                    "arguments", "Map arrays and objects through stdin or staged files."));
            }
            const auto replacement = value->is_string() ? value->get<std::string>() : value->dump();
            arg.replace(token, end - token + 1U, replacement);
            token += replacement.size();
        }
        expanded.push_back(std::move(arg));
    }
    return Result<std::vector<std::string>>::Ok(std::move(expanded));
}

[[nodiscard]] std::string status_code_for_command_status(const Status& status) {
    switch (status.code()) {
    case ErrorCode::kTimeout: return "OO-COMMAND-TIMEOUT-001";
    case ErrorCode::kPluginError: return "OO-COMMAND-EXIT-001";
    case ErrorCode::kFileNotFound: return "OO-COMMAND-OUTPUT-001";
    case ErrorCode::kJsonSyntax: return "OO-COMMAND-OUTPUT-002";
    case ErrorCode::kInvalidArgument: return "OO-COMMAND-SPEC-001";
    case ErrorCode::kResourceExhausted: return "OO-COMMAND-RESOURCE-001";
    default: return "OO-COMMAND-RUNTIME-001";
    }
}

void emit_command_diagnostic(runtime::RunContext& context,
                             const compiler::PlanNode& node,
                             const Status& status) {
    diagnostics::Diagnostic diagnostic;
    diagnostic.severity = diagnostics::Severity::kError;
    diagnostic.code = status_code_for_command_status(status);
    diagnostic.message = status.message();
    diagnostic.run_id = context.run_id();
    diagnostic.node_id = node.node_id;
    diagnostic.field_path = status.field_path();
    diagnostic.suggestion = status.suggestion();
    context.diagnostic_sink().emit(std::move(diagnostic));
}

[[nodiscard]] const compiler::PlanPinContract* find_output_pin(
    const compiler::PlanNode& node,
    std::string_view output_pin_id) noexcept {
    const auto it = std::find_if(node.outputs.begin(), node.outputs.end(), [&](const auto& pin) {
        return pin.pin_id == output_pin_id;
    });
    return it == node.outputs.end() ? nullptr : &(*it);
}

[[nodiscard]] DataPayload string_to_payload(std::string value) {
    return DataPayload(value.begin(), value.end());
}

[[nodiscard]] Result<artifact::ArtifactDescriptor> command_artifact_descriptor_for_result(
    const CommandSpec& spec,
    const compiler::PlanNode& node,
    const compiler::PlanPinContract& output,
    const CommandResult& result) {
    auto size = checked_regular_file_size(result.output_path,
                                          spec.max_output_bytes,
                                          "output_file");
    if (size.is_error()) return Result<artifact::ArtifactDescriptor>::Error(size.status());

    auto digest = file_digest(result.output_path, "output_file");
    if (digest.is_error()) return Result<artifact::ArtifactDescriptor>::Error(digest.status());

    artifact::ArtifactDescriptor descriptor;
    descriptor.artifact.artifact_id = node.node_id + "." + output.pin_id;
    descriptor.artifact.schema_id = output.schema_id;
    descriptor.artifact.schema_version = std::to_string(output.contract_version);
    descriptor.artifact.media_type = spec.output_artifact_media_type;
    descriptor.artifact.artifact_uri =
        "artifact://command/" + node.node_id + "/" + output.pin_id;
    descriptor.artifact.digest = std::move(digest).value();
    descriptor.artifact.size_bytes = size.value();
    descriptor.artifact.producer_node_id = node.node_id;
    descriptor.artifact.producer_plugin_id =
        node.plugin_id.empty() ? owned(kCommandPluginId) : node.plugin_id;
    descriptor.artifact.producer_plugin_version =
        spec.cache_identity.empty() ? node.adapter_id : spec.cache_identity;

    descriptor.transport.kind = artifact::ArtifactTransportKind::kFile;
    descriptor.transport.root_id = "command.staging_directory";
    descriptor.transport.path = spec.output_file;
    descriptor.transport.content_encoding = spec.output_artifact_content_encoding;
    descriptor.transport.attributes["command.output_file"] = spec.output_file;
    descriptor.transport.attributes["command.cache_identity"] = spec.cache_identity;
    descriptor.attributes["command.executable"] = spec.executable.filename().string();
    descriptor.attributes["command.staging_kept"] = result.kept_staging ? "true" : "false";

    artifact::ArtifactPathPolicy policy;
    policy.base_root = result.staging_directory;
    policy.allow_path_traversal = false;
    policy.require_existing_file = true;
    policy.require_size_match = true;
    auto status = artifact::validate_artifact_descriptor(descriptor, policy);
    if (!status.ok()) return Result<artifact::ArtifactDescriptor>::Error(std::move(status));
    return Result<artifact::ArtifactDescriptor>::Ok(std::move(descriptor));
}

[[nodiscard]] Result<DataPayload> command_input_for_node(
    const CommandRuntimeOptions& options,
    const compiler::PlanNode& node,
    runtime::RunContext& context) {
    const auto default_it = options.default_inputs_by_node_id.find(node.node_id);
    const auto default_payload = default_it == options.default_inputs_by_node_id.end()
        ? options.default_input_payload
        : default_it->second;
    const compiler::PlanPinContract* input = nullptr;
    for (const auto& candidate : node.inputs) {
        if (candidate.kind != blueprint::PinKind::kData) continue;
        if (input != nullptr) {
            return Result<DataPayload>::Error(command_error(
                ErrorCode::kInvalidArgument,
                "command node supports exactly one data input pin in this slice",
                "inputs",
                "Use one payload input; exec pins stay on the Framework control plane."));
        }
        input = &candidate;
    }
    if (input == nullptr) {
        return Result<DataPayload>::Ok(default_payload);
    }
    const auto bindings = context.data_input_bindings(node.node_id);
    const auto binding_it = std::find_if(bindings.begin(), bindings.end(), [&](const auto& binding) {
        return binding.target_pin_id == input->pin_id;
    });
    if (binding_it == bindings.end()) {
        if (default_it != options.default_inputs_by_node_id.end()) {
            return Result<DataPayload>::Ok(default_payload);
        }
        return Result<DataPayload>::Error(command_error(
            ErrorCode::kMissingDependency,
            "command node input has no upstream data binding",
            "edges",
            "Connect the command input pin or provide a default command input."));
    }
    if (context.has_data(node.node_id, input->pin_id, input->schema_id, input->type_id)) {
        return Result<DataPayload>::Ok(context.get_data(node.node_id,
                                                        input->pin_id,
                                                        input->schema_id,
                                                        input->type_id));
    }
    if (!context.has_data(binding_it->source_node_id,
                          binding_it->source_pin_id,
                          binding_it->schema_id,
                          binding_it->source_type_id)) {
        return Result<DataPayload>::Error(command_error(
            ErrorCode::kMissingDependency,
            "command node upstream payload is missing",
            "data",
            "Ensure the upstream node writes the command input payload."));
    }
    return Result<DataPayload>::Ok(context.get_data(binding_it->source_node_id,
                                                    binding_it->source_pin_id,
                                                    binding_it->schema_id,
                                                    binding_it->source_type_id));
}

[[nodiscard]] std::optional<CommandSpec> spec_for_node(const CommandRuntimeOptions& options,
                                                       const compiler::PlanNode& node) {
    const auto by_node = options.specs_by_node_id.find(node.node_id);
    if (by_node != options.specs_by_node_id.end()) return by_node->second;
    const auto by_executor = options.specs_by_executor_key.find(
        runtime::node_executor_key(node));
    if (by_executor != options.specs_by_executor_key.end()) {
        return by_executor->second;
    }
    const auto by_manifest = options.specs_by_manifest_node_id.find(node.manifest_node_id);
    if (by_manifest != options.specs_by_manifest_node_id.end()) return by_manifest->second;
    return std::nullopt;
}

[[nodiscard]] std::vector<std::string> command_manifest_ids(const CommandRuntimeOptions& options) {
    std::vector<std::string> ids;
    if (options.specs_by_executor_key.empty() &&
        options.specs_by_manifest_node_id.empty()) {
        ids.push_back(options.default_manifest_node_id);
    }
    for (const auto& [executor_key, _] : options.specs_by_executor_key) {
        ids.push_back(executor_key);
    }
    for (const auto& [manifest_id, _] : options.specs_by_manifest_node_id) {
        ids.push_back(manifest_id);
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

#ifdef _WIN32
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

[[nodiscard]] std::string build_windows_command_line(const ProcessRunRequest& request) {
    std::string command_line = quote_windows_arg(request.executable.string());
    for (const auto& arg : request.arguments) {
        command_line.push_back(' ');
        command_line += quote_windows_arg(arg);
    }
    return command_line;
}
#endif

}  // namespace

plugin::PluginManifest command_plugin_manifest() {
    plugin::PluginManifest manifest;
    manifest.plugin_id = owned(kCommandPluginId);
    manifest.name = "OpenOcean Command Runtime";
    manifest.version = "0.8.0";
    manifest.abi_version = "m08";
    manifest.runtime_requirements = {plugin::RuntimeRequirement{"openocean.runtime", ">=0.8"}};
    manifest.nodes = {command_node_manifest()};
    return manifest;
}

std::vector<schema::Schema> command_schemas() {
    schema::Schema json_payload;
    json_payload.name = owned(kCommandJsonSchemaId);
    json_payload.version = 1;
    json_payload.description =
        "Generic JSON payload exchanged between Blueprint nodes and external commands.";
    json_payload.fields = {
        command_field("payload",
                      schema::FieldType::kObject,
                      false,
                      "Optional envelope for arbitrary command input or output JSON."),
    };

    schema::Schema artifact_payload;
    artifact_payload.name = owned(kCommandArtifactSchemaId);
    artifact_payload.version = 1;
    artifact_payload.description =
        "Framework artifact descriptor payload produced by external commands.";
    artifact_payload.fields = {
        command_field("kind",
                      schema::FieldType::kString,
                      true,
                      "Must be openocean.artifact_descriptor."),
        command_field("artifact",
                      schema::FieldType::kObject,
                      true,
                      "ArtifactRef facts used by cache and provenance."),
        command_field("transport",
                      schema::FieldType::kObject,
                      true,
                      "File, memory-map, or external URI transport facts."),
    };

    schema::Schema spec;
    spec.name = owned(kCommandSpecSchemaId);
    spec.version = 1;
    spec.description =
        "External command launch, staging, timeout, output, and cache contract.";
    spec.fields = {
        command_field("executable", schema::FieldType::kString, true, "Trusted executable path."),
        command_field("arguments", schema::FieldType::kArray, false, "Process arguments with staging tokens."),
        command_field("staging_root", schema::FieldType::kString, false, "Writable staging root directory."),
        command_field("input_file", schema::FieldType::kString, false, "Relative staged input file name."),
        command_field("output_file", schema::FieldType::kString, false, "Relative staged output file name."),
        command_field("output_pin_id", schema::FieldType::kString, false, "Plan output pin that receives JSON."),
        command_field("cache_identity", schema::FieldType::kString, true, "Stable command contract identity."),
        command_field("timeout_millis", schema::FieldType::kInt64, false, "Process timeout in milliseconds."),
        command_field("expected_exit_code", schema::FieldType::kInt64, false, "Expected process exit code."),
        command_field("max_stdout_bytes", schema::FieldType::kInt64, false, "Maximum captured stdout bytes."),
        command_field("max_stderr_bytes", schema::FieldType::kInt64, false, "Maximum captured stderr bytes."),
        command_field("max_output_bytes", schema::FieldType::kInt64, false, "Maximum output payload bytes."),
        command_field("require_json_input", schema::FieldType::kBool, false, "Require staged input to be JSON."),
        command_field("require_json_output", schema::FieldType::kBool, false, "Require staged output to be JSON."),
        command_field("output_as_artifact", schema::FieldType::kBool, false, "Treat output_file as an artifact file and publish an artifact descriptor."),
        command_field("output_artifact_media_type", schema::FieldType::kString, false, "Media type for artifact output descriptors."),
        command_field("output_artifact_content_encoding", schema::FieldType::kString, false, "Transport content encoding for artifact output descriptors."),
        command_field("keep_staging_on_failure", schema::FieldType::kBool, false, "Retain staging after failure."),
        command_field("keep_staging_on_success", schema::FieldType::kBool, false, "Retain staging after success."),
        command_field("allow_path_traversal", schema::FieldType::kBool, false, "Allow trusted tests to escape staging."),
    };

    return {json_payload, artifact_payload, spec};
}

std::vector<types::PinType> command_pin_types() {
    return {command_pin_type(), command_artifact_pin_type()};
}

types::TypeRegistry command_type_registry() {
    types::TypeRegistry registry;
    for (auto type : command_pin_types()) {
        const auto result = registry.register_type(std::move(type));
        if (!result.ok()) throw std::logic_error("command PinType registration failed");
    }
    return registry;
}

Status validate_command_spec(const CommandSpec& spec) {
    if (spec.executable.empty()) {
        return command_error(ErrorCode::kInvalidArgument,
                             "command executable is empty",
                             "executable",
                             "Provide an absolute path to a trusted executable.");
    }
    if (contains_nul(spec.executable.string())) {
        return command_error(ErrorCode::kInvalidArgument,
                             "command executable contains a NUL byte",
                             "executable",
                             "Remove embedded NUL bytes from the executable path.");
    }
    std::error_code ec;
    if (!std::filesystem::exists(spec.executable, ec) ||
        !std::filesystem::is_regular_file(spec.executable, ec)) {
        return command_error(ErrorCode::kFileNotFound,
                             "command executable does not exist",
                             "executable",
                             "Provide an existing executable file path.");
    }
    if (spec.output_pin_id.empty()) {
        return command_error(ErrorCode::kInvalidArgument,
                             "command output_pin_id is empty",
                             "output_pin_id",
                             "Bind command output to a declared ExecutionPlan output pin.");
    }
    if (contains_nul(spec.cache_identity)) {
        return command_error(ErrorCode::kInvalidArgument,
                             "command cache_identity contains a NUL byte",
                             "cache_identity",
                             "Remove embedded NUL bytes from command cache identity.");
    }
    if (spec.timeout <= std::chrono::milliseconds::zero() || spec.timeout > kMaxTimeout) {
        return command_error(ErrorCode::kInvalidArgument,
                             "command timeout is outside allowed bounds",
                             "timeout",
                             "Use a positive timeout no larger than 24 hours.");
    }
    if (spec.max_stdout_bytes == 0U || spec.max_stderr_bytes == 0U || spec.max_output_bytes == 0U) {
        return command_error(ErrorCode::kInvalidArgument,
                             "command byte limits must be positive",
                             "max_bytes",
                             "Set positive stdout, stderr, and output byte limits.");
    }
    if (contains_nul(spec.input_file) || contains_nul(spec.output_file)) {
        return command_error(ErrorCode::kInvalidArgument,
                             "command file name contains a NUL byte",
                             "input_file",
                             "Remove embedded NUL bytes from command file names.");
    }
    if (contains_nul(spec.output_artifact_media_type) ||
        contains_nul(spec.output_artifact_content_encoding)) {
        return command_error(ErrorCode::kInvalidArgument,
                             "command artifact metadata contains a NUL byte",
                             "output_artifact",
                             "Remove embedded NUL bytes from artifact metadata.");
    }
    if (spec.output_as_artifact) {
        if (spec.output_artifact_media_type.empty()) {
            return command_error(ErrorCode::kInvalidArgument,
                                 "command artifact media type is empty",
                                 "output_artifact_media_type",
                                 "Declare the media type of the artifact output.");
        }
        if (spec.output_artifact_content_encoding.empty()) {
            return command_error(ErrorCode::kInvalidArgument,
                                 "command artifact content encoding is empty",
                                 "output_artifact_content_encoding",
                                 "Declare the transport content encoding for the artifact output.");
        }
        if (std::filesystem::path(spec.output_file).is_absolute() ||
            path_has_parent_ref(std::filesystem::path(spec.output_file))) {
            return command_error(ErrorCode::kInvalidArgument,
                                 "command artifact output_file escapes the staging directory",
                                 "output_file",
                                 "Use a relative artifact path under command staging.");
        }
    }
    if (!spec.allow_path_traversal) {
        if (std::filesystem::path(spec.input_file).is_absolute() ||
            path_has_parent_ref(std::filesystem::path(spec.input_file))) {
            return command_error(ErrorCode::kInvalidArgument,
                                 "command input_file escapes the staging directory",
                                 "input_file",
                                 "Use a relative file name inside staging.");
        }
        if (std::filesystem::path(spec.output_file).is_absolute() ||
            path_has_parent_ref(std::filesystem::path(spec.output_file))) {
            return command_error(ErrorCode::kInvalidArgument,
                                 "command output_file escapes the staging directory",
                                 "output_file",
                                 "Use a relative file name inside staging.");
        }
    }
    for (std::size_t index = 0; index < spec.arguments.size(); ++index) {
        if (contains_nul(spec.arguments[index])) {
            return command_error(ErrorCode::kInvalidArgument,
                                 "command argument contains a NUL byte",
                                 "arguments." + std::to_string(index),
                                 "Remove embedded NUL bytes from command arguments.");
        }
    }
    return Status::Ok();
}

void to_json(nlohmann::json& j, const CommandSpec& spec) {
    j = nlohmann::json{
        {"executable", spec.executable.string()},
        {"arguments", spec.arguments},
        {"staging_root", spec.staging_root.string()},
        {"input_file", spec.input_file},
        {"output_file", spec.output_file},
        {"output_pin_id", spec.output_pin_id},
        {"cache_identity", spec.cache_identity},
        {"timeout_millis", spec.timeout.count()},
        {"expected_exit_code", spec.expected_exit_code},
        {"max_stdout_bytes", spec.max_stdout_bytes},
        {"max_stderr_bytes", spec.max_stderr_bytes},
        {"max_output_bytes", spec.max_output_bytes},
        {"require_json_input", spec.require_json_input},
        {"require_json_output", spec.require_json_output},
        {"input_via_stdin", spec.input_via_stdin},
        {"output_from_stdout", spec.output_from_stdout},
        {"output_as_artifact", spec.output_as_artifact},
        {"output_artifact_media_type", spec.output_artifact_media_type},
        {"output_artifact_content_encoding", spec.output_artifact_content_encoding},
        {"keep_staging_on_failure", spec.keep_staging_on_failure},
        {"keep_staging_on_success", spec.keep_staging_on_success},
        {"allow_path_traversal", spec.allow_path_traversal},
    };
}

void from_json(const nlohmann::json& j, CommandSpec& spec) {
    spec.executable = std::filesystem::path(j.value("executable", ""));
    spec.arguments = j.value("arguments", std::vector<std::string>{});
    spec.staging_root = std::filesystem::path(j.value("staging_root", ""));
    spec.input_file = j.value("input_file", "input.json");
    spec.output_file = j.value("output_file", "output.json");
    spec.output_pin_id = j.value("output_pin_id", "output");
    spec.cache_identity = j.value("cache_identity", "");
    spec.timeout = std::chrono::milliseconds(j.value("timeout_millis", 30000LL));
    spec.expected_exit_code = j.value("expected_exit_code", 0);
    spec.max_stdout_bytes = j.value("max_stdout_bytes", static_cast<std::size_t>(64U * 1024U));
    spec.max_stderr_bytes = j.value("max_stderr_bytes", static_cast<std::size_t>(64U * 1024U));
    spec.max_output_bytes = j.value("max_output_bytes", static_cast<std::size_t>(1024U * 1024U));
    spec.require_json_input = j.value("require_json_input", true);
    spec.require_json_output = j.value("require_json_output", true);
    spec.input_via_stdin = j.value("input_via_stdin", false);
    spec.output_from_stdout = j.value("output_from_stdout", false);
    spec.output_as_artifact = j.value("output_as_artifact", false);
    spec.output_artifact_media_type =
        j.value("output_artifact_media_type", "application/octet-stream");
    spec.output_artifact_content_encoding =
        j.value("output_artifact_content_encoding", "binary");
    spec.keep_staging_on_failure = j.value("keep_staging_on_failure", false);
    spec.keep_staging_on_success = j.value("keep_staging_on_success", false);
    spec.allow_path_traversal = j.value("allow_path_traversal", false);
}

std::string command_spec_to_json(const CommandSpec& spec) {
    nlohmann::json j = spec;
    return j.dump();
}

Result<CommandSpec> command_spec_from_json(std::string_view json_text) {
    const auto parsed = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (parsed.is_discarded()) {
        return Result<CommandSpec>::Error(command_error(
            ErrorCode::kJsonSyntax,
            "CommandSpec JSON is malformed",
            "command_spec",
            "Provide a valid JSON object for CommandSpec."));
    }
    try {
        auto spec = parsed.get<CommandSpec>();
        auto status = validate_command_spec(spec);
        if (!status.ok()) return Result<CommandSpec>::Error(std::move(status));
        return Result<CommandSpec>::Ok(std::move(spec));
    } catch (const std::exception& e) {
        return Result<CommandSpec>::Error(command_error(
            ErrorCode::kParseError,
            std::string("CommandSpec JSON cannot be decoded: ") + e.what(),
            "command_spec",
            "Check CommandSpec field types."));
    }
}

Result<StagingArea> FileStaging::prepare(const CommandSpec& spec,
                                         const DataPayload& input_payload) const {
    auto status = validate_command_spec(spec);
    if (!status.ok()) return Result<StagingArea>::Error(std::move(status));
    if (spec.require_json_input && !parse_json_payload(input_payload)) {
        return Result<StagingArea>::Error(command_error(
            ErrorCode::kJsonSyntax,
            "command input payload is not valid JSON",
            "input",
            "Write a UTF-8 JSON object payload for command input."));
    }

    auto root = spec.staging_root.empty() ? std::filesystem::temp_directory_path()
                                          : spec.staging_root;
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    if (ec || !std::filesystem::is_directory(root, ec)) {
        return Result<StagingArea>::Error(command_error(
            ErrorCode::kIoError,
            "failed to create command staging root",
            "staging_root",
            "Check staging_root permissions or choose another directory."));
    }

    StagingArea area;
    area.directory = (root / ("openocean_command_" + random_suffix())).lexically_normal();
    std::filesystem::create_directory(area.directory, ec);
    if (ec) {
        return Result<StagingArea>::Error(command_error(
            ErrorCode::kIoError,
            "failed to create command staging directory",
            "staging_root",
            "Check staging_root permissions or choose another directory."));
    }

    auto input_path = checked_child_path(area.directory,
                                        spec.input_file,
                                        spec.allow_path_traversal,
                                        "input_file");
    if (input_path.is_error()) {
        (void)cleanup(area);
        return Result<StagingArea>::Error(input_path.status());
    }
    auto output_path = checked_child_path(area.directory,
                                         spec.output_file,
                                         spec.allow_path_traversal,
                                         "output_file");
    if (output_path.is_error()) {
        (void)cleanup(area);
        return Result<StagingArea>::Error(output_path.status());
    }
    area.input_path = std::move(input_path).value();
    area.output_path = std::move(output_path).value();

    std::filesystem::create_directories(area.input_path.parent_path(), ec);
    if (ec) {
        (void)cleanup(area);
        return Result<StagingArea>::Error(command_error(
            ErrorCode::kIoError,
            "failed to create command input parent directory",
            "input_file",
            "Keep input_file inside a writable staging directory."));
    }
    status = write_binary_file(area.input_path, input_payload);
    if (!status.ok()) {
        (void)cleanup(area);
        return Result<StagingArea>::Error(std::move(status));
    }
    std::filesystem::create_directories(area.output_path.parent_path(), ec);
    if (ec) {
        (void)cleanup(area);
        return Result<StagingArea>::Error(command_error(
            ErrorCode::kIoError,
            "failed to create command output parent directory",
            "output_file",
            "Keep output_file inside a writable staging directory."));
    }
    return Result<StagingArea>::Ok(std::move(area));
}

Result<DataPayload> FileStaging::read_output(const CommandSpec& spec,
                                              const StagingArea& area) const {
    if (spec.output_as_artifact) {
        auto size = checked_regular_file_size(area.output_path,
                                              spec.max_output_bytes,
                                              "output_file");
        if (size.is_error()) return Result<DataPayload>::Error(size.status());
        return Result<DataPayload>::Ok({});
    }
    auto payload = read_binary_file_limited(area.output_path, spec.max_output_bytes);
    if (payload.is_error()) return payload;
    if (spec.require_json_output && !parse_json_payload(payload.value())) {
        return Result<DataPayload>::Error(command_error(
            ErrorCode::kJsonSyntax,
            "command output payload is not valid JSON",
            "output_file",
            "Write a UTF-8 JSON object payload to the declared command output file."));
    }
    return payload;
}

Status FileStaging::cleanup(const StagingArea& area) const {
    if (area.directory.empty()) return Status::Ok();
    std::error_code ec;
    std::filesystem::remove_all(area.directory, ec);
    if (ec) {
        return command_error(ErrorCode::kIoError,
                             "failed to cleanup command staging directory",
                             "staging",
                             "Inspect permissions and remove the staging directory manually.");
    }
    return Status::Ok();
}

Result<ProcessResult> ProcessRunner::run(const ProcessRunRequest& request) const {
    if (request.cancellation.is_cancelled()) return Result<ProcessResult>::Error(command_error(
        ErrorCode::kCancelled, "command cancelled before launch", "cancellation",
        "Start a new run to execute this command."));
    if (request.executable.empty()) {
        return Result<ProcessResult>::Error(command_error(
            ErrorCode::kInvalidArgument,
            "process executable is empty",
            "executable",
            "Provide an executable path."));
    }
    if (request.timeout <= std::chrono::milliseconds::zero() || request.timeout > kMaxTimeout) {
        return Result<ProcessResult>::Error(command_error(
            ErrorCode::kInvalidArgument,
            "process timeout is outside allowed bounds",
            "timeout",
            "Use a positive timeout no larger than 24 hours."));
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(request.working_directory, ec)) {
        return Result<ProcessResult>::Error(command_error(
            ErrorCode::kInvalidArgument,
            "process working directory does not exist",
            "working_directory",
            "Create the working directory before launching the command."));
    }

    const auto execution_deadline = std::chrono::steady_clock::now() + request.timeout;
    process::ProcessWorkerPermit worker_permit;
    if (request.worker_budget) {
        auto permit = request.worker_budget->acquire(request.budget_owner, execution_deadline,
                                                     request.cancellation);
        if (permit.is_error()) return Result<ProcessResult>::Error(permit.status());
        worker_permit = std::move(permit).value();
    }
    const auto stdout_path = request.working_directory / ".openocean_stdout.txt";
    const auto stderr_path = request.working_directory / ".openocean_stderr.txt";

#ifdef _WIN32
    SECURITY_ATTRIBUTES security_attributes;
    security_attributes.nLength = sizeof(SECURITY_ATTRIBUTES);
    security_attributes.lpSecurityDescriptor = nullptr;
    security_attributes.bInheritHandle = TRUE;

    HANDLE stdout_handle = CreateFileA(stdout_path.string().c_str(),
                                       GENERIC_WRITE,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       &security_attributes,
                                       CREATE_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL,
                                       nullptr);
    HANDLE stderr_handle = CreateFileA(stderr_path.string().c_str(),
                                       GENERIC_WRITE,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       &security_attributes,
                                       CREATE_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL,
                                       nullptr);
    const auto stdin_source = request.stdin_path.empty()
        ? std::string{"NUL"} : request.stdin_path.string();
    HANDLE stdin_handle = CreateFileA(stdin_source.c_str(),
                                      GENERIC_READ,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      &security_attributes,
                                      OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL,
                                      nullptr);
    if (stdout_handle == INVALID_HANDLE_VALUE || stderr_handle == INVALID_HANDLE_VALUE ||
        stdin_handle == INVALID_HANDLE_VALUE) {
        if (stdout_handle != INVALID_HANDLE_VALUE) CloseHandle(stdout_handle);
        if (stderr_handle != INVALID_HANDLE_VALUE) CloseHandle(stderr_handle);
        if (stdin_handle != INVALID_HANDLE_VALUE) CloseHandle(stdin_handle);
        return Result<ProcessResult>::Error(command_error(
            ErrorCode::kIoError,
            "failed to open command stdio capture files",
            "stdio",
            "Check staging directory permissions."));
    }

    STARTUPINFOEXA startup_info{};
    startup_info.StartupInfo.cb = sizeof(STARTUPINFOEXA);
    startup_info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup_info.StartupInfo.hStdInput = stdin_handle;
    startup_info.StartupInfo.hStdOutput = stdout_handle;
    startup_info.StartupInfo.hStdError = stderr_handle;

    process::detail::InheritedHandles inherited({stdin_handle, stdout_handle, stderr_handle});
    if (!inherited.valid()) {
        CloseHandle(stdin_handle); CloseHandle(stdout_handle); CloseHandle(stderr_handle);
        return Result<ProcessResult>::Error(command_error(ErrorCode::kIoError,
            "failed to restrict command handle inheritance", "stdio",
            "Check Windows process attribute support and handle permissions."));
    }
    startup_info.lpAttributeList = inherited.get();
    PROCESS_INFORMATION process_info{};
    auto command_line = build_windows_command_line(request);
    std::vector<char> command_buffer(command_line.begin(), command_line.end());
    command_buffer.push_back('\0');
    std::string executable = request.executable.string();
    std::string working_directory = request.working_directory.string();

    const BOOL created = CreateProcessA(executable.c_str(),
                                        command_buffer.data(),
                                        nullptr,
                                        nullptr,
                                        TRUE,
                                        CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                                        nullptr,
                                        working_directory.c_str(),
                                        &startup_info.StartupInfo,
                                        &process_info);
    CloseHandle(stdout_handle);
    CloseHandle(stderr_handle);
    CloseHandle(stdin_handle);
    if (!created) {
        return Result<ProcessResult>::Error(command_error(
            ErrorCode::kIoError,
            "failed to launch command process",
            "executable",
            "Check executable path and permissions."));
    }

    process::detail::ProcessJob process_job;
    if (!process_job.bind_and_resume(process_info.hProcess, process_info.hThread)) {
        CloseHandle(process_info.hThread);
        CloseHandle(process_info.hProcess);
        return Result<ProcessResult>::Error(command_error(
            ErrorCode::kIoError, "failed to isolate command process tree",
            "process_tree", "Check Job Object permissions and nesting restrictions."));
    }
    ProcessResult result;
    const auto deadline = execution_deadline;
    DWORD wait_result = WAIT_TIMEOUT;
    while (!request.cancellation.is_cancelled() && std::chrono::steady_clock::now() < deadline) {
        wait_result = WaitForSingleObject(process_info.hProcess, 10U);
        if (wait_result != WAIT_TIMEOUT) break;
    }
    if (wait_result == WAIT_TIMEOUT) {
        result.timed_out = !request.cancellation.is_cancelled();
        (void)process_job.terminate(process_info.hProcess);
    } else if (wait_result != WAIT_OBJECT_0) {
        (void)process_job.terminate(process_info.hProcess);
        CloseHandle(process_info.hThread);
        CloseHandle(process_info.hProcess);
        return Result<ProcessResult>::Error(command_error(
            ErrorCode::kIoError,
            "failed while waiting for command process",
            "process",
            "Retry the command or inspect the operating system process state."));
    }

    DWORD exit_code = 0;
    if (GetExitCodeProcess(process_info.hProcess, &exit_code)) {
        result.exit_code = static_cast<int>(exit_code);
    }
    const bool cleaned = process_job.terminate(process_info.hProcess);
    CloseHandle(process_info.hThread);
    CloseHandle(process_info.hProcess);
    if (!cleaned) worker_permit.mark_cleanup_failed();
    if (!cleaned) return Result<ProcessResult>::Error(command_error(
        ErrorCode::kIoError, "command process tree cleanup failed", "process_tree",
        "Inspect owned process tree and operating system diagnostics."));
#else
    const int stdout_fd = ::open(stdout_path.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0600);
    const int stderr_fd = ::open(stderr_path.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0600);
    const int stdin_fd = ::open(request.stdin_path.empty()
                                    ? "/dev/null" : request.stdin_path.c_str(), O_RDONLY);
    if (stdout_fd < 0 || stderr_fd < 0 || stdin_fd < 0) {
        if (stdout_fd >= 0) ::close(stdout_fd);
        if (stderr_fd >= 0) ::close(stderr_fd);
        if (stdin_fd >= 0) ::close(stdin_fd);
        return Result<ProcessResult>::Error(command_error(
            ErrorCode::kIoError,
            "failed to open command stdio capture files",
            "stdio",
            "Check staging directory permissions."));
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(stdout_fd);
        ::close(stderr_fd);
        ::close(stdin_fd);
        return Result<ProcessResult>::Error(command_error(
            ErrorCode::kIoError,
            "failed to launch command process",
            "executable",
            "Check executable path and permissions."));
    }
    if (pid == 0) {
        if (!process::detail::isolate_child()) _exit(126);
        if (::dup2(stdin_fd, STDIN_FILENO) < 0 ||
            ::dup2(stdout_fd, STDOUT_FILENO) < 0 ||
            ::dup2(stderr_fd, STDERR_FILENO) < 0) _exit(126);
        ::close(stdout_fd);
        ::close(stderr_fd);
        ::close(stdin_fd);
        if (::chdir(request.working_directory.c_str()) != 0) _exit(126);

        std::vector<std::string> owned_args;
        owned_args.reserve(request.arguments.size() + 1U);
        owned_args.push_back(request.executable.string());
        owned_args.insert(owned_args.end(), request.arguments.begin(), request.arguments.end());
        std::vector<char*> argv;
        argv.reserve(owned_args.size() + 1U);
        for (auto& arg : owned_args) argv.push_back(arg.data());
        argv.push_back(nullptr);
        ::execv(request.executable.c_str(), argv.data());
        _exit(127);
    }
    if (!process::detail::bind_child(pid)) {
        (void)::kill(pid, SIGKILL);
    }
    ::close(stdout_fd);
    ::close(stderr_fd);
    ::close(stdin_fd);

    ProcessResult result;
    int status = 0;
    const auto deadline = execution_deadline;
    while (true) {
        const pid_t waited = ::waitpid(pid, &status, WNOHANG);
        if (waited == pid) break;
        if (waited < 0 && errno == EINTR) continue;
        if (waited < 0) {
            (void)process::detail::terminate_tree(pid);
            (void)process::detail::reap_child(pid, status);
            return Result<ProcessResult>::Error(command_error(
                ErrorCode::kIoError,
                "failed while waiting for command process",
                "process",
                "Retry the command or inspect the operating system process state."));
        }
        if (request.cancellation.is_cancelled() || std::chrono::steady_clock::now() >= deadline) {
            result.timed_out = !request.cancellation.is_cancelled();
            (void)process::detail::terminate_tree(pid);
            const bool reaped = process::detail::reap_child(pid, status);
            if (!reaped) worker_permit.mark_cleanup_failed();
            if (!reaped) return Result<ProcessResult>::Error(command_error(
                ErrorCode::kIoError, "command process cleanup timed out", "process_tree",
                "Inspect owned process tree and operating system diagnostics."));
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const bool descendants_cleaned = process::detail::terminate_tree(pid);
    if (!descendants_cleaned) worker_permit.mark_cleanup_failed();
    if (!descendants_cleaned) return Result<ProcessResult>::Error(command_error(
        ErrorCode::kIoError, "command descendant cleanup failed", "process_tree",
        "Inspect owned process tree and operating system diagnostics."));
    if (WIFEXITED(status)) {
        result.exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result.exit_code = 128 + WTERMSIG(status);
    }
#endif

    if (request.cancellation.is_cancelled()) return Result<ProcessResult>::Error(command_error(
        ErrorCode::kCancelled, "command execution cancelled", "cancellation",
        "The owned process tree has been stopped."));
    bool stdout_truncated = false;
    auto stdout_text = read_text_file_limited(stdout_path, request.max_stdout_bytes, stdout_truncated);
    if (stdout_text.is_error()) return Result<ProcessResult>::Error(stdout_text.status());
    bool stderr_truncated = false;
    auto stderr_text = read_text_file_limited(stderr_path, request.max_stderr_bytes, stderr_truncated);
    if (stderr_text.is_error()) return Result<ProcessResult>::Error(stderr_text.status());

    result.stdout_text = std::move(stdout_text).value();
    result.stderr_text = std::move(stderr_text).value();
    result.stdout_truncated = stdout_truncated;
    result.stderr_truncated = stderr_truncated;
    return Result<ProcessResult>::Ok(std::move(result));
}

CommandResult CommandRuntime::run(const CommandSpec& spec,
                                  const DataPayload& input_payload,
                                  concurrency::CancellationToken cancellation,
                                  std::shared_ptr<process::ProcessWorkerBudget> worker_budget,
                                  const void* budget_owner) const {
    CommandResult result;
    FileStaging staging;

    auto area_result = staging.prepare(spec, input_payload);
    if (area_result.is_error()) {
        result.status = area_result.status();
        return result;
    }
    auto area = std::move(area_result).value();
    result.staging_directory = area.directory;
    result.output_path = area.output_path;

    ProcessRunRequest request;
    request.cancellation = std::move(cancellation);
    request.worker_budget = std::move(worker_budget);
    request.budget_owner = budget_owner;
    request.executable = spec.executable;
    auto arguments = expand_arguments(spec.arguments, area, input_payload);
    if (arguments.is_error()) {
        result.status = arguments.status();
        (void)staging.cleanup(area);
        return result;
    }
    request.arguments = std::move(arguments).value();
    request.working_directory = area.directory;
    if (spec.input_via_stdin) request.stdin_path = area.input_path;
    request.timeout = spec.timeout;
    request.max_stdout_bytes = spec.max_stdout_bytes;
    request.max_stderr_bytes = spec.max_stderr_bytes;

    ProcessRunner runner;
    auto process = runner.run(request);
    if (process.is_error()) {
        result.status = process.status();
        if (!spec.keep_staging_on_failure) {
            const auto cleanup_status = staging.cleanup(area);
            if (cleanup_status.is_error()) result.status = cleanup_status;
        }
        result.kept_staging = spec.keep_staging_on_failure;
        return result;
    }

    auto process_result = std::move(process).value();
    result.exit_code = process_result.exit_code;
    result.timed_out = process_result.timed_out;
    result.stdout_truncated = process_result.stdout_truncated;
    result.stderr_truncated = process_result.stderr_truncated;
    result.stdout_text = std::move(process_result.stdout_text);
    result.stderr_text = std::move(process_result.stderr_text);

    if (result.timed_out) {
        result.status = command_error(
            ErrorCode::kTimeout,
            "command process timed out",
            "timeout",
            "Increase timeout or make the external model observe cancellation sooner.");
    } else if (result.exit_code != spec.expected_exit_code) {
        result.status = command_error(
            ErrorCode::kPluginError,
            "command process exited with code " + std::to_string(result.exit_code) +
                (result.stderr_text.empty() ? std::string{} : ": " + result.stderr_text),
            "exit_code",
            "Inspect stderr and the command plugin contract.");
    } else {
        if (spec.output_from_stdout) {
            if (result.stdout_truncated) {
                result.status = command_error(
                    ErrorCode::kResourceExhausted,
                    "command stdout exceeds max_stdout_bytes",
                    "max_stdout_bytes", "Reduce output or raise the declared limit.");
            } else if (spec.require_json_output &&
                       nlohmann::json::parse(result.stdout_text, nullptr, false).is_discarded()) {
                result.status = command_error(
                    ErrorCode::kJsonSyntax, "command stdout is not valid JSON",
                    "stdout", "Emit one complete JSON value to stdout.");
            } else {
                result.output_payload.assign(result.stdout_text.begin(), result.stdout_text.end());
                result.status = Status::Ok();
            }
        } else {
            auto output = staging.read_output(spec, area);
            if (output.is_error()) {
                result.status = output.status();
            } else {
                result.output_payload = std::move(output).value();
                result.status = Status::Ok();
            }
        }
    }

    const bool keep = result.ok()
        ? (spec.keep_staging_on_success || spec.output_as_artifact)
        : spec.keep_staging_on_failure;
    if (!keep) {
        auto cleanup_status = staging.cleanup(area);
        if (result.ok() && cleanup_status.is_error()) result.status = cleanup_status;
    }
    result.kept_staging = keep;
    return result;
}

Status install_command_node_executor(runtime::NodeExecutorRegistry& registry,
                                     CommandRuntimeOptions options) {
    if (options.default_manifest_node_id.empty()) {
        return command_error(ErrorCode::kInvalidArgument,
                             "default command manifest node id is empty",
                             "default_manifest_node_id",
                             "Provide the manifest_node_id used by command nodes.");
    }

    auto executor_options = std::make_shared<CommandRuntimeOptions>(std::move(options));
    auto executor = [executor_options](const compiler::PlanNode& node,
                                       runtime::RunContext& context) {
        auto spec = spec_for_node(*executor_options, node);
        if (!spec.has_value()) {
            auto status = command_error(ErrorCode::kInvalidArgument,
                                        "no CommandSpec registered for command node",
                                        "command_spec",
                                        "Register a CommandSpec by node_id or manifest_node_id.");
            emit_command_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        const auto* output = find_output_pin(node, spec->output_pin_id);
        if (output == nullptr) {
            auto status = command_error(ErrorCode::kInvalidArgument,
                                        "command output pin is not declared by the plan node",
                                        "output_pin_id",
                                        "Declare the CommandSpec output_pin_id on the ExecutionPlan node.");
            emit_command_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        if (executor_options->require_cache_identity &&
            (spec->cache_identity.empty() || node.adapter_id != spec->cache_identity)) {
            auto status = command_error(ErrorCode::kInvalidArgument,
                                        "command cache_identity must match PlanNode adapter_id",
                                        "adapter_id",
                                        "Put a stable command spec digest or version in PlanNode::adapter_id so Runtime cache keys change when the external command contract changes.");
            emit_command_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        auto input = command_input_for_node(*executor_options, node, context);
        if (input.is_error()) {
            auto status = input.status();
            emit_command_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        CommandRuntime runtime;
        auto result = runtime.run(*spec, input.value(), context.cancellation_token(),
                                  executor_options->worker_budget, executor_options->budget_owner);
        if (!result.ok()) {
            emit_command_diagnostic(context, node, result.status);
            throw std::runtime_error(result.status.message());
        }
        DataPayload output_payload;
        if (spec->output_as_artifact) {
            auto descriptor = command_artifact_descriptor_for_result(*spec, node, *output, result);
            if (descriptor.is_error()) {
                auto status = descriptor.status();
                emit_command_diagnostic(context, node, status);
                throw std::runtime_error(status.message());
            }
            output_payload = string_to_payload(
                artifact::artifact_descriptor_to_json(descriptor.value()));
        } else {
            output_payload = std::move(result.output_payload);
        }
        context.put_data(node.node_id,
                         output->pin_id,
                         output->schema_id,
                         output->type_id,
                         std::move(output_payload));
    };

    for (const auto& manifest_id : command_manifest_ids(*executor_options)) {
        if (!registry.register_executor(manifest_id, executor, concurrency::TaskKind::kIoBound)) {
            return command_error(ErrorCode::kInvalidArgument,
                                 "command executor manifest_node_id is already registered",
                                 "manifest_node_id",
                                 "Use a unique command manifest_node_id per registry.");
        }
    }
    return Status::Ok();
}

}  // namespace openocean::command
