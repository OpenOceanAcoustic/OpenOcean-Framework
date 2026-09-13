#include "openocean/plugin/sdk.hpp"

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/io/path_encoding.hpp"
#include "openocean/io/yaml.hpp"
#include "openocean/project/models.hpp"
#include "openocean/wire/stable_abi.hpp"

#include <nlohmann/json.hpp>

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace openocean::plugin {

namespace {

using OrderedJson = nlohmann::ordered_json;

inline constexpr std::uint64_t kMaxSdkLogBytesPerRun = 16ULL * 1024ULL * 1024U;
inline constexpr std::uint64_t kMaxApkgArchiveBytes = 512ULL * 1024ULL * 1024U;
inline constexpr std::size_t kMaxApkgArchiveEntries = 4096U;

[[nodiscard]] std::string owned(std::string_view value) {
    return std::string(value);
}

[[nodiscard]] Status sdk_status(ErrorCode code,
                                std::string message,
                                std::string field_path,
                                std::string suggestion) {
    return Status::Error(code,
                         std::move(message),
                         "plugin.sdk",
                         {},
                         {},
                         std::move(field_path),
                         std::move(suggestion));
}

[[nodiscard]] Status validation_status(
    const contracts::ContractValidationResult& validation,
    std::string message,
    std::string fallback_field = "sdk.validation") {
    std::string field = std::move(fallback_field);
    std::string suggestion = "Inspect SDK validation diagnostics.";
    if (!validation.diagnostics.empty()) {
        field = validation.diagnostics.front().field_path;
        suggestion = validation.diagnostics.front().suggestion;
        if (!validation.diagnostics.front().message.empty()) {
            message += ": " + validation.diagnostics.front().message;
        }
    }
    return sdk_status(ErrorCode::kInvalidArgument,
                      std::move(message),
                      std::move(field),
                      std::move(suggestion));
}

void add_error(contracts::ContractValidationResult& result,
               std::string code,
               std::string message,
               std::string field_path,
               std::string suggestion = {}) {
    result.add_error(std::move(code),
                     std::move(message),
                     std::move(field_path),
                     std::move(suggestion));
}

[[nodiscard]] std::vector<EditorFieldSpec> stable_fields(
    const EditorPayloadSpec& payload) {
    auto fields = payload.fields;
    std::stable_sort(fields.begin(), fields.end(), [](const auto& lhs,
                                                      const auto& rhs) {
        return lhs.display_order < rhs.display_order;
    });
    return fields;
}

[[nodiscard]] std::string safe_token(std::string_view value) {
    std::string token;
    token.reserve(value.size());
    for (const char ch : value) {
        const bool ok = (ch >= 'a' && ch <= 'z') ||
                        (ch >= 'A' && ch <= 'Z') ||
                        (ch >= '0' && ch <= '9');
        token.push_back(ok ? ch : '_');
    }
    if (token.empty()) token = "openocean_plugin";
    return token;
}

[[nodiscard]] std::string bounded_stub_token(
    const PluginStubDescriptor& descriptor) {
    constexpr std::size_t kReadablePrefixBytes = 20U;
    constexpr std::size_t kDigestCharacters = 20U;

    const auto identity = !descriptor.manifest_node_id.empty()
                              ? std::string_view(descriptor.manifest_node_id)
                          : !descriptor.schema_id.empty()
                              ? std::string_view(descriptor.schema_id)
                              : std::string_view(descriptor.name);
    auto prefix = safe_token(identity);
    if (prefix.size() > kReadablePrefixBytes) {
        prefix.resize(kReadablePrefixBytes);
    }

    hashing::HashBuilder builder;
    builder.update("openocean.sdk.stub_path.v1");
    builder.update(descriptor.plugin_id);
    builder.update("\0");
    builder.update(descriptor.plugin_version);
    builder.update("\0");
    builder.update(descriptor.name);
    builder.update("\0");
    builder.update(std::to_string(static_cast<int>(descriptor.target)));
    const auto digest = builder.finalize().to_hex().substr(0U, kDigestCharacters);
    return prefix + "_" + digest;
}

[[nodiscard]] bool contains_nul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}

[[nodiscard]] bool path_has_parent_ref(const std::filesystem::path& path) {
    return std::any_of(path.begin(), path.end(), [](const auto& part) {
        return part == "..";
    });
}

[[nodiscard]] std::string rel_string(const std::filesystem::path& path) {
    return io::path_to_utf8(path);
}

[[nodiscard]] bool unsafe_relative_path(const std::filesystem::path& path) {
    const auto text = rel_string(path);
    return text.empty() ||
           text.size() > 240U ||
           contains_nul(text) ||
           path.is_absolute() ||
           path_has_parent_ref(path);
}

[[nodiscard]] bool path_is_within(const std::filesystem::path& candidate,
                                  const std::filesystem::path& root) {
    std::error_code ec;
    const auto normalized_root = std::filesystem::weakly_canonical(root, ec);
    if (ec) return false;
    const auto normalized_candidate = std::filesystem::weakly_canonical(candidate, ec);
    if (ec) return false;
    auto candidate_it = normalized_candidate.begin();
    for (auto root_it = normalized_root.begin(); root_it != normalized_root.end();
         ++root_it, ++candidate_it) {
        if (candidate_it == normalized_candidate.end() || *candidate_it != *root_it) {
            return false;
        }
    }
    return normalized_candidate != normalized_root;
}

[[nodiscard]] bool path_is_under_logs(const std::filesystem::path& path) {
    auto it = path.begin();
    if (it == path.end()) return false;
    return rel_string(*it) == "logs";
}

[[nodiscard]] std::string digest_text(std::string_view content) {
    hashing::HashBuilder builder;
    builder.update("openocean.sdk.file.v1");
    builder.update(content);
    return "xxh256:" + builder.finalize().to_hex();
}

[[nodiscard]] std::string digest_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) return {};
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return digest_text(buffer.str());
}

[[nodiscard]] std::string read_binary_file_content(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) return {};
    return std::string(std::istreambuf_iterator<char>(file),
                       std::istreambuf_iterator<char>());
}

[[nodiscard]] std::string package_digest(
    const std::map<std::string, std::string>& file_digests) {
    hashing::HashBuilder builder;
    builder.update("openocean.sdk.apkg.v1");
    for (const auto& [path, digest] : file_digests) {
        builder.update(path);
        builder.update("\n");
        builder.update(digest);
        builder.update("\n");
    }
    return "xxh256:" + builder.finalize().to_hex();
}

[[nodiscard]] std::filesystem::path interface_file_path(
    const contracts::PayloadSchema& schema) {
    return std::filesystem::path("interfaces") /
           (safe_token(schema.schema_id) + ".json");
}

[[nodiscard]] OrderedJson interface_metadata_json(
    const contracts::PayloadSchema& schema) {
    OrderedJson metadata;
    metadata["format"] = "openocean.stable_interface.v1";
    metadata["stable_abi_version"] = std::string(wire::kStableAbiVersion);
    metadata["payload_encoding"] = std::string(wire::kStablePayloadEncoding);
    metadata["schema_id"] = schema.schema_id;
    metadata["schema_version"] = schema.schema_version;
    metadata["interface_hash"] = wire::interface_hash_for_schema(schema);
    auto canonical = OrderedJson::parse(wire::canonical_payload_schema_json(schema),
                                        nullptr,
                                        false);
    metadata["canonical_schema"] = canonical.is_discarded()
                                       ? OrderedJson::object()
                                       : std::move(canonical);
    return metadata;
}

[[nodiscard]] OrderedJson interface_package_entry(
    const contracts::PayloadSchema& schema) {
    return OrderedJson{
        {"schema_id", schema.schema_id},
        {"schema_version", schema.schema_version},
        {"interface_hash", wire::interface_hash_for_schema(schema)},
        {"path", rel_string(interface_file_path(schema))},
    };
}

[[nodiscard]] OrderedJson sdk_log_options_json(const SdkLogOptions& options) {
    OrderedJson log;
    log["enabled"] = options.enabled;
    log["minimum_level"] = owned(to_string(options.minimum_level));
    log["capture_stdout"] = options.capture_stdout;
    log["capture_stderr"] = options.capture_stderr;
    log["include_payload_summary"] = options.include_payload_summary;
    log["include_artifact_summary"] = options.include_artifact_summary;
    log["max_bytes_per_run"] = options.max_bytes_per_run;
    log["relative_log_path"] = rel_string(options.relative_log_path);
    log["attributes"] = OrderedJson::object();
    for (const auto& [key, value] : options.attributes) {
        log["attributes"][key] = value;
    }
    return log;
}

[[nodiscard]] std::string sdk_log_readme(const PluginSdkPackage& package) {
    std::ostringstream out;
    out << "# OpenOcean SDK developer log\n\n";
    out << "This package declares an opt-in developer log policy for plugin "
           "authors.\n";
    out << "The runtime truth remains RunSnapshot, diagnostics, output "
           "descriptors, and reports generated from snapshots.\n\n";
    out << "- plugin_id: " << package.spec.plugin_id << "\n";
    out << "- plugin_version: " << package.spec.version << "\n";
    out << "- minimum_level: " << to_string(package.sdk_log.minimum_level) << "\n";
    out << "- relative_log_path: " << rel_string(package.sdk_log.relative_log_path)
        << "\n";
    out << "- max_bytes_per_run: " << package.sdk_log.max_bytes_per_run << "\n";
    out << "- capture_stdout: " << (package.sdk_log.capture_stdout ? "true" : "false")
        << "\n";
    out << "- capture_stderr: " << (package.sdk_log.capture_stderr ? "true" : "false")
        << "\n\n";
    out << "Use this log only for development inspection. Do not store the only "
           "copy of payloads, artifacts, or reproducibility facts in logs.\n";
    out << "Large outputs should be returned as framework-owned artifacts and "
           "summarized in RunSnapshot.\n";
    return out.str();
}

[[nodiscard]] std::string sdk_log_example(const PluginSdkPackage& package) {
    std::ostringstream out;
    out << "2026-01-01T00:00:00Z INFO plugin=" << package.spec.plugin_id
        << " version=" << package.spec.version
        << " node=sample_node message=\"worker initialized\"\n";
    out << "2026-01-01T00:00:00Z DEBUG plugin=" << package.spec.plugin_id
        << " node=sample_node message=\"payload summary: fields validated\"\n";
    out << "2026-01-01T00:00:00Z INFO plugin=" << package.spec.plugin_id
        << " node=sample_node message=\"output summary: artifact descriptors committed\"\n";
    return out.str();
}

[[nodiscard]] Status write_text_file(const std::filesystem::path& path,
                                     std::string_view content) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
        return sdk_status(ErrorCode::kIoError,
                          "failed to create SDK output directory",
                          io::path_to_utf8(path.parent_path()),
                          "Choose a writable package directory.");
    }
    auto temp = path;
    temp += ".tmp";
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        if (!file.is_open()) {
            return sdk_status(ErrorCode::kIoError,
                              "failed to open SDK output file",
                              io::path_to_utf8(path),
                              "Choose a writable package directory.");
        }
        file.write(content.data(),
                   static_cast<std::streamsize>(content.size()));
        if (!file.good()) {
            return sdk_status(ErrorCode::kIoError,
                              "failed to write SDK output file",
                              io::path_to_utf8(path),
                              "Check available disk space and permissions.");
        }
    }
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        std::error_code remove_ec;
        if (std::filesystem::is_regular_file(path, remove_ec) && !remove_ec) {
            std::filesystem::remove(path, remove_ec);
            if (!remove_ec) {
                ec.clear();
                std::filesystem::rename(temp, path, ec);
            }
        }
    }
    if (ec) {
        std::filesystem::remove(temp, ec);
        return sdk_status(ErrorCode::kIoError,
                          "failed to commit SDK output file",
                          io::path_to_utf8(path),
                          "Check package directory permissions.");
    }
    return Status::Ok();
}

[[nodiscard]] Status write_generated_file(const std::filesystem::path& root,
                                          const GeneratedFile& file) {
    const auto path = root / file.relative_path;
    auto status = write_text_file(path, file.content);
    if (!status.ok()) return status;
#ifndef _WIN32
    if (file.kind == GeneratedFileKind::kRuntimeBinary) {
        std::error_code ec;
        std::filesystem::permissions(path, std::filesystem::perms::owner_exec |
            std::filesystem::perms::group_exec | std::filesystem::perms::others_exec,
            std::filesystem::perm_options::add, ec);
        if (ec) return sdk_status(ErrorCode::kIoError,
            "failed to set packaged runtime executable permissions", rel_string(file.relative_path),
            "Use a filesystem supporting executable plugin files.");
    }
#endif
    return Status::Ok();
}


[[nodiscard]] Result<std::string> read_text_file(
    const std::filesystem::path& path,
    std::string field_path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        return Result<std::string>::Error(sdk_status(
            ErrorCode::kFileNotFound,
            "SDK package file is missing",
            std::move(field_path),
            "Rebuild the .apkg directory package."));
    }
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        return Result<std::string>::Error(sdk_status(
            ErrorCode::kInvalidArgument,
            "SDK package path is not a regular file",
            std::move(field_path),
            "Use regular files inside the .apkg package."));
    }
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return Result<std::string>::Error(sdk_status(
            ErrorCode::kIoError,
            "failed to open SDK package file",
            std::move(field_path),
            "Check package permissions."));
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return Result<std::string>::Ok(buffer.str());
}

[[nodiscard]] std::string python_type_for(contracts::PayloadValueType type) {
    switch (type) {
    case contracts::PayloadValueType::kString:
        return "str";
    case contracts::PayloadValueType::kFloat64:
        return "float";
    case contracts::PayloadValueType::kInt64:
        return "int";
    case contracts::PayloadValueType::kBool:
        return "bool";
    case contracts::PayloadValueType::kJson:
        return "dict[str, object]";
    case contracts::PayloadValueType::kArrayFloat64:
    case contracts::PayloadValueType::kTensorFloat64:
        return "list[float]";
    case contracts::PayloadValueType::kArtifactRef:
        return "str";
    case contracts::PayloadValueType::kUnknown:
        return "object";
    }
    return "object";
}

[[nodiscard]] OrderedJson field_json(const EditorFieldSpec& field) {
    OrderedJson j;
    j["id"] = field.id;
    j["display_name"] = field.display_name.empty() ? field.id : field.display_name;
    j["display_order"] = field.display_order;
    j["type"] = owned(contracts::to_string(field.type));
    j["required"] = field.required;
    j["default_value"] = field.default_value;
    j["unit"] = field.unit;
    if (field.min) j["min"] = *field.min;
    if (field.max) j["max"] = *field.max;
    j["enum_values"] = field.enum_values;
    j["shape"] = field.shape;
    j["semantic_tags"] = field.semantic_tags;
    j["description"] = field.description;
    j["editor"] = OrderedJson{
        {"display_order", field.display_order},
        {"display_name", field.display_name.empty() ? field.id : field.display_name},
        {"group", field.group},
        {"parent_path", field.parent_path},
        {"visibility", field.visibility.empty() ? "normal" : field.visibility},
        {"importance", std::string(to_string(field.importance))},
        {"widget", field.widget},
        {"connectable", field.connectable},
    };
    return j;
}

[[nodiscard]] bool is_python_keyword(std::string_view value) noexcept {
    static constexpr std::string_view keywords[] = {
        "False", "None", "True", "and", "as", "assert", "async", "await",
        "break", "class", "continue", "def", "del", "elif", "else", "except",
        "finally", "for", "from", "global", "if", "import", "in", "is",
        "lambda", "nonlocal", "not", "or", "pass", "raise", "return", "try",
        "while", "with", "yield",
    };
    return std::find(std::begin(keywords), std::end(keywords), value) != std::end(keywords);
}

[[nodiscard]] std::string python_identifier_for(std::string_view field_id) {
    std::string out;
    out.reserve(field_id.size());
    for (char ch : field_id) {
        const auto uch = static_cast<unsigned char>(ch);
        if (std::isalnum(uch) || ch == '_') {
            out.push_back(ch);
        } else {
            out.push_back('_');
        }
    }
    if (out.empty() || std::isdigit(static_cast<unsigned char>(out.front()))) {
        out.insert(out.begin(), '_');
    }
    if (is_python_keyword(out)) out += "_";
    return out;
}

[[nodiscard]] std::string python_literal_from_json(const OrderedJson& value) {
    if (value.is_null()) return "None";
    if (value.is_boolean()) return value.get<bool>() ? "True" : "False";
    if (value.is_string()) return OrderedJson(value.get<std::string>()).dump();
    if (value.is_number()) return value.dump();
    if (value.is_array()) {
        std::string out = "[";
        for (std::size_t i = 0; i < value.size(); ++i) {
            if (i != 0U) out += ", ";
            out += python_literal_from_json(value.at(i));
        }
        out += "]";
        return out;
    }
    if (value.is_object()) {
        std::string out = "{";
        bool first = true;
        for (const auto& [key, item] : value.items()) {
            if (!first) out += ", ";
            first = false;
            out += OrderedJson(key).dump();
            out += ": ";
            out += python_literal_from_json(item);
        }
        out += "}";
        return out;
    }
    return "None";
}

[[nodiscard]] bool python_default_literal(const EditorFieldSpec& field, std::string& out) {
    if (field.default_value.empty()) return false;
    auto parsed = OrderedJson::parse(field.default_value, nullptr, false);
    if (!parsed.is_discarded()) {
        out = python_literal_from_json(parsed);
        return true;
    }
    if (field.type == contracts::PayloadValueType::kString) {
        out = OrderedJson(field.default_value).dump();
        return true;
    }
    return false;
}

[[nodiscard]] std::string pydantic_class_source(const EditorPayloadSpec& payload,
                                                const std::string& class_name) {
    std::string source;
    source += "from pydantic import BaseModel, ConfigDict, Field\n\n";
    source += "class " + class_name + "(BaseModel):\n";
    source += "    model_config = ConfigDict(populate_by_name=True)\n";
    const auto fields = stable_fields(payload);
    if (fields.empty()) {
        source += "    pass\n";
        return source;
    }
    for (const auto& field : fields) {
        const auto type = python_type_for(field.type);
        const auto identifier = python_identifier_for(field.id);
        source += "    ";
        source += identifier;
        source += ": ";
        source += type;
        if (!field.required) source += " | None";
        source += " = Field(";
        if (field.required) {
            source += "...";
        } else if (std::string default_literal; python_default_literal(field, default_literal)) {
            source += "default=" + default_literal;
        } else {
            source += "default=None";
        }
        source += ", alias=\"" + field.id + "\", description=\"" + field.description + "\")\n";
    }
    return source;
}

[[nodiscard]] OrderedJson node_json(const EditorNodeSpec& node) {
    OrderedJson j;
    j["id"] = node.id;
    j["display_name"] = node.display_name;
    j["parameter_schema_ids"] = node.parameter_schema_ids;
    j["input_schema_ids"] = node.input_schema_ids;
    j["output_schema_ids"] = node.output_schema_ids;
    return j;
}

[[nodiscard]] EditorPayloadSpec arithmetic_request_payload() {
    EditorFieldSpec lhs;
    lhs.id = "lhs";
    lhs.display_name = "Left";
    lhs.type = contracts::PayloadValueType::kFloat64;
    lhs.required = true;
    lhs.unit = "1";
    lhs.description = "Left operand for the arithmetic example.";
    lhs.display_order = 1;

    EditorFieldSpec rhs;
    rhs.id = "rhs";
    rhs.display_name = "Right";
    rhs.type = contracts::PayloadValueType::kFloat64;
    rhs.required = true;
    rhs.unit = "1";
    rhs.description = "Right operand for the arithmetic example.";
    rhs.display_order = 2;

    return SdkPayloadBuilder(owned(kArithmeticRequestSchemaId), "1")
        .description("Stable request payload for the M14 SDK arithmetic example.")
        .field(std::move(lhs))
        .field(std::move(rhs))
        .build();
}

[[nodiscard]] EditorPayloadSpec arithmetic_result_payload() {
    EditorFieldSpec sum;
    sum.id = "sum";
    sum.display_name = "Sum";
    sum.type = contracts::PayloadValueType::kFloat64;
    sum.required = true;
    sum.unit = "1";
    sum.description = "Computed sum for the arithmetic example.";
    sum.display_order = 1;

    return SdkPayloadBuilder(owned(kArithmeticResultSchemaId), "1")
        .description("Stable result payload for the M14 SDK arithmetic example.")
        .field(std::move(sum))
        .build();
}

[[nodiscard]] EditorNodeSpec arithmetic_node() {
    return SdkNodeBuilder(owned(kArithmeticExampleNodeId), "Arithmetic Sum")
        .input_schema(owned(kArithmeticRequestSchemaId))
        .output_schema(owned(kArithmeticResultSchemaId))
        .input_mode(InputMode::kMemory)
        .streaming_mode(StreamingMode::kNone)
        .build();
}

[[nodiscard]] EditorPayloadSpec core_chain_request_payload() {
    auto number = [](std::string id,
                     std::string display_name,
                     std::string default_value,
                     std::size_t order) {
        EditorFieldSpec spec;
        spec.id = std::move(id);
        spec.display_name = std::move(display_name);
        spec.type = contracts::PayloadValueType::kFloat64;
        spec.required = true;
        spec.default_value = std::move(default_value);
        spec.unit = "1";
        spec.description = "Deterministic numeric input for the CoreChain APKG gate.";
        spec.display_order = order;
        spec.group = "Inputs";
        spec.visibility = "primary";
        spec.widget = "number";
        spec.connectable = true;
        return spec;
    };

    EditorFieldSpec mode;
    mode.id = "mode";
    mode.display_name = "Mode";
    mode.type = contracts::PayloadValueType::kString;
    mode.required = false;
    mode.default_value = "\"sum\"";
    mode.description = "Mock worker mode. CoreChain v1 uses sum.";
    mode.display_order = 3;
    mode.group = "Runtime";
    mode.visibility = "advanced";
    mode.widget = "select";
    mode.enum_values = {"sum"};
    mode.connectable = true;

    return SdkPayloadBuilder(owned(kCoreChainRequestSchemaId), "1")
        .description("Stable request payload for the OpenOcean CoreChain APKG gate.")
        .field(number("lhs", "Left", "1.0", 1))
        .field(number("rhs", "Right", "1.0", 2))
        .field(std::move(mode))
        .build();
}

[[nodiscard]] EditorPayloadSpec core_chain_result_payload() {
    EditorFieldSpec result;
    result.id = "result";
    result.display_name = "Result";
    result.type = contracts::PayloadValueType::kFloat64;
    result.required = true;
    result.unit = "1";
    result.description = "Computed sum emitted by the process worker.";
    result.display_order = 1;
    result.group = "Outputs";
    result.visibility = "primary";
    result.widget = "number";
    result.connectable = true;

    EditorFieldSpec mode;
    mode.id = "mode";
    mode.display_name = "Mode";
    mode.type = contracts::PayloadValueType::kString;
    mode.required = false;
    mode.description = "Worker mode echoed by the mock process worker.";
    mode.display_order = 2;
    mode.group = "Outputs";
    mode.visibility = "normal";
    mode.widget = "text";
    mode.connectable = true;

    return SdkPayloadBuilder(owned(kCoreChainResultSchemaId), "1")
        .description("Stable result payload for the OpenOcean CoreChain APKG gate.")
        .field(std::move(result))
        .field(std::move(mode))
        .build();
}

[[nodiscard]] EditorNodeSpec core_chain_node() {
    return SdkNodeBuilder(owned(kCoreChainNodeId), "CoreChain Sum")
        .input_schema(owned(kCoreChainRequestSchemaId))
        .output_schema(owned(kCoreChainResultSchemaId))
        .input_mode(InputMode::kMemory)
        .streaming_mode(StreamingMode::kNone)
        .build();
}

}  // namespace

std::string_view to_string(PluginStubTarget target) noexcept {
    switch (target) {
    case PluginStubTarget::kCppSdk:
        return "cpp_sdk";
    case PluginStubTarget::kPythonPydantic:
        return "python_pydantic";
    case PluginStubTarget::kCommandExecutable:
        return "command_executable";
    case PluginStubTarget::kProcessWorker:
        return "process_worker";
    case PluginStubTarget::kUnknown:
        return "unknown";
    }
    return "unknown";
}

PluginStubTarget plugin_stub_target_from_string(std::string_view text) noexcept {
    if (text == "cpp_sdk") return PluginStubTarget::kCppSdk;
    if (text == "python_pydantic") return PluginStubTarget::kPythonPydantic;
    if (text == "command_executable") return PluginStubTarget::kCommandExecutable;
    if (text == "process_worker") return PluginStubTarget::kProcessWorker;
    return PluginStubTarget::kUnknown;
}

std::filesystem::path generated_stub_relative_path(
    const PluginStubDescriptor& descriptor) {
    const auto name = bounded_stub_token(descriptor);
    switch (descriptor.target) {
    case PluginStubTarget::kCppSdk:
        return std::filesystem::path("stubs") / "cpp" / (name + ".hpp");
    case PluginStubTarget::kPythonPydantic:
        return std::filesystem::path("stubs") / "python" / (name + ".py");
    case PluginStubTarget::kCommandExecutable:
        return std::filesystem::path("stubs") / "command" / (name + ".json");
    case PluginStubTarget::kProcessWorker:
        return std::filesystem::path("stubs") / "process" / (name + ".json");
    case PluginStubTarget::kUnknown:
        break;
    }
    return {};
}

std::string_view to_string(SdkExecutorKind kind) noexcept {
    switch (kind) {
    case SdkExecutorKind::kInProcessCpp:
        return "in_process_cpp";
    case SdkExecutorKind::kPythonPydantic:
        return "python_pydantic";
    case SdkExecutorKind::kCommandExecutable:
        return "command_executable";
    case SdkExecutorKind::kProcessWorker:
        return "process_worker";
    case SdkExecutorKind::kBlueprintProgram:
        return "blueprint_program";
    case SdkExecutorKind::kUnknown:
        return "unknown";
    }
    return "unknown";
}

SdkExecutorKind sdk_executor_kind_from_string(std::string_view text) noexcept {
    if (text == "in_process_cpp") return SdkExecutorKind::kInProcessCpp;
    if (text == "python_pydantic") return SdkExecutorKind::kPythonPydantic;
    if (text == "command_executable") return SdkExecutorKind::kCommandExecutable;
    if (text == "process_worker") return SdkExecutorKind::kProcessWorker;
    if (text == "blueprint_program") return SdkExecutorKind::kBlueprintProgram;
    return SdkExecutorKind::kUnknown;
}

std::string_view to_string(GeneratedFileKind kind) noexcept {
    switch (kind) {
    case GeneratedFileKind::kPackageMetadata:
        return "package_metadata";
    case GeneratedFileKind::kPackageSpec:
        return "package_spec";
    case GeneratedFileKind::kManifestJson:
        return "manifest_json";
    case GeneratedFileKind::kSchemaJson:
        return "schema_json";
    case GeneratedFileKind::kInterfaceJson:
        return "interface_json";
    case GeneratedFileKind::kEditorJson:
        return "editor_json";
    case GeneratedFileKind::kEditorYaml:
        return "editor_yaml";
    case GeneratedFileKind::kCppStub:
        return "cpp_stub";
    case GeneratedFileKind::kPythonStub:
        return "python_stub";
    case GeneratedFileKind::kCommandStub:
        return "command_stub";
    case GeneratedFileKind::kProcessWorkerStub:
        return "process_worker_stub";
    case GeneratedFileKind::kRuntimeBinary:
        return "runtime_binary";
    case GeneratedFileKind::kSampleGraph:
        return "sample_graph";
    case GeneratedFileKind::kSamplePayload:
        return "sample_payload";
    case GeneratedFileKind::kDeveloperLog:
        return "developer_log";
    case GeneratedFileKind::kLicense:
        return "license";
    case GeneratedFileKind::kDigestJson:
        return "digest_json";
    case GeneratedFileKind::kBlueprintAsset:
        return "blueprint_asset";
    case GeneratedFileKind::kDependencyLock:
        return "dependency_lock";
    case GeneratedFileKind::kBundledPackage:
        return "bundled_package";
    case GeneratedFileKind::kUnknown:
        return "unknown";
    }
    return "unknown";
}

namespace {

[[nodiscard]] GeneratedFileKind generated_file_kind_from_string(
    std::string_view value) noexcept {
    for (const auto kind : {GeneratedFileKind::kPackageMetadata,
                            GeneratedFileKind::kPackageSpec,
                            GeneratedFileKind::kManifestJson,
                            GeneratedFileKind::kSchemaJson,
                            GeneratedFileKind::kInterfaceJson,
                            GeneratedFileKind::kEditorJson,
                            GeneratedFileKind::kEditorYaml,
                            GeneratedFileKind::kCppStub,
                            GeneratedFileKind::kPythonStub,
                            GeneratedFileKind::kCommandStub,
                            GeneratedFileKind::kProcessWorkerStub,
                            GeneratedFileKind::kRuntimeBinary,
                            GeneratedFileKind::kSampleGraph,
                            GeneratedFileKind::kSamplePayload,
                            GeneratedFileKind::kDeveloperLog,
                            GeneratedFileKind::kLicense,
                            GeneratedFileKind::kDigestJson,
                            GeneratedFileKind::kBlueprintAsset,
                            GeneratedFileKind::kDependencyLock,
                            GeneratedFileKind::kBundledPackage}) {
        if (to_string(kind) == value) return kind;
    }
    return GeneratedFileKind::kUnknown;
}

}  // namespace

[[nodiscard]] Status archive_status(std::string message,
                                    archive* handle,
                                    std::string field = "archive_path") {
    const char* detail = handle == nullptr ? nullptr : archive_error_string(handle);
    if (detail != nullptr && *detail != '\0') message += ": " + std::string(detail);
    return sdk_status(ErrorCode::kIoError,
                      std::move(message),
                      std::move(field),
                      "Rebuild the APKG archive and verify filesystem permissions.");
}

[[nodiscard]] std::filesystem::path archive_staging_path(
    const std::filesystem::path&) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
           ("openocean_apkg_" + std::to_string(stamp));
}

std::string_view to_string(CertificationFaultKind kind) noexcept {
    switch (kind) {
    case CertificationFaultKind::kWorkerCrash:
        return "worker_crash";
    case CertificationFaultKind::kRunTimeout:
        return "run_timeout";
    case CertificationFaultKind::kMalformedJson:
        return "malformed_json";
    case CertificationFaultKind::kRequestIdMismatch:
        return "request_id_mismatch";
    case CertificationFaultKind::kOutputLimit:
        return "output_limit";
    case CertificationFaultKind::kUnknown:
        return "unknown";
    }
    return "unknown";
}

CertificationFaultKind certification_fault_kind_from_string(
    std::string_view text) noexcept {
    if (text == "worker_crash") return CertificationFaultKind::kWorkerCrash;
    if (text == "run_timeout") return CertificationFaultKind::kRunTimeout;
    if (text == "malformed_json") return CertificationFaultKind::kMalformedJson;
    if (text == "request_id_mismatch") {
        return CertificationFaultKind::kRequestIdMismatch;
    }
    if (text == "output_limit") return CertificationFaultKind::kOutputLimit;
    return CertificationFaultKind::kUnknown;
}

contracts::ContractValidationResult validate_certification_fault_fixture(
    const CertificationFaultFixture& fixture) {
    contracts::ContractValidationResult result;
    if (fixture.format != kCertificationFaultFixtureFormat) {
        add_error(result, "OO-SDK-CERT-001",
                  "certification fault fixture format is unsupported",
                  "certification_fault_fixture.format",
                  "Use openocean.apkg.certification_fault_fixture.");
    }
    if (fixture.format_version != kCertificationFaultFixtureVersion) {
        add_error(result, "OO-SDK-CERT-002",
                  "certification fault fixture version is unsupported",
                  "certification_fault_fixture.format_version",
                  "Use certification fault fixture version 1.");
    }

    const auto healthy = OrderedJson::parse(fixture.healthy_payload_json,
                                            nullptr, false);
    if (fixture.healthy_payload_json.size() > 64ULL * 1024U ||
        contains_nul(fixture.healthy_payload_json) ||
        !healthy.is_object()) {
        add_error(result, "OO-SDK-CERT-003",
                  "healthy recovery payload must be a bounded JSON object",
                  "certification_fault_fixture.healthy_payload",
                  "Declare a JSON object no larger than 64 KiB.");
    }
    if (fixture.cases.empty() || fixture.cases.size() > 32U) {
        add_error(result, "OO-SDK-CERT-004",
                  "certification fault fixture must contain 1 to 32 cases",
                  "certification_fault_fixture.cases",
                  "Declare only fault cases implemented by the candidate worker.");
    }

    std::set<std::string> ids;
    for (std::size_t index = 0; index < fixture.cases.size(); ++index) {
        const auto& fault = fixture.cases[index];
        const auto base = "certification_fault_fixture.cases[" +
                          std::to_string(index) + "]";
        const bool valid_id = !fault.id.empty() && fault.id.size() <= 128U &&
            !contains_nul(fault.id) &&
            std::all_of(fault.id.begin(), fault.id.end(), [](unsigned char ch) {
                return std::isalnum(ch) != 0 || ch == '.' || ch == '_' || ch == '-';
            });
        if (!valid_id) {
            add_error(result, "OO-SDK-CERT-005",
                      "certification fault case id is invalid",
                      base + ".id",
                      "Use 1 to 128 ASCII letters, digits, '.', '_' or '-'.");
        } else if (!ids.insert(fault.id).second) {
            add_error(result, "OO-SDK-CERT-006",
                      "certification fault case id is duplicated",
                      base + ".id",
                      "Use a unique stable id for every fault case.");
        }
        if (fault.kind == CertificationFaultKind::kUnknown) {
            add_error(result, "OO-SDK-CERT-007",
                      "certification fault kind is unknown",
                      base + ".kind",
                      "Use a supported certification fault kind.");
        }
        const auto payload = OrderedJson::parse(fault.payload_json,
                                                nullptr, false);
        if (fault.payload_json.size() > 64ULL * 1024U ||
            contains_nul(fault.payload_json) ||
            !payload.is_object()) {
            add_error(result, "OO-SDK-CERT-008",
                      "certification fault payload must be a bounded JSON object",
                      base + ".payload",
                      "Declare a JSON object no larger than 64 KiB.");
        }
        if (fault.timeout_ms == 0U || fault.timeout_ms > 60ULL * 1000U) {
            add_error(result, "OO-SDK-CERT-009",
                      "certification fault timeout is outside the allowed range",
                      base + ".timeout_ms",
                      "Use a timeout from 1 to 60000 milliseconds.");
        }
        if (fault.max_message_bytes == 0U ||
            fault.max_message_bytes > 16ULL * 1024ULL * 1024U) {
            add_error(result, "OO-SDK-CERT-010",
                      "certification fault message limit is outside the allowed range",
                      base + ".max_message_bytes",
                      "Use a positive limit no larger than 16 MiB.");
        }
    }
    return result;
}

nlohmann::ordered_json certification_fault_fixture_to_json(
    const CertificationFaultFixture& fixture) {
    OrderedJson value;
    value["format"] = fixture.format;
    value["format_version"] = fixture.format_version;
    value["healthy_payload"] = OrderedJson::parse(
        fixture.healthy_payload_json, nullptr, false);
    value["cases"] = OrderedJson::array();
    for (const auto& fault : fixture.cases) {
        value["cases"].push_back(OrderedJson{
            {"id", fault.id},
            {"kind", owned(to_string(fault.kind))},
            {"payload", OrderedJson::parse(fault.payload_json, nullptr, false)},
            {"timeout_ms", fault.timeout_ms},
            {"max_message_bytes", fault.max_message_bytes},
        });
    }
    return value;
}

Result<CertificationFaultFixture> certification_fault_fixture_from_json(
    std::string_view text) {
    const auto value = OrderedJson::parse(text, nullptr, false);
    if (!value.is_object() || !value.contains("cases") ||
        !value.at("cases").is_array()) {
        return Result<CertificationFaultFixture>::Error(sdk_status(
            ErrorCode::kJsonSyntax,
            "certification fault fixture is not a valid JSON object",
            "certification_fault_fixture",
            "Regenerate the fixture with the OpenOcean SDK."));
    }

    CertificationFaultFixture fixture;
    try {
        fixture.format = value.value("format", std::string{});
        fixture.format_version = value.value("format_version", 0U);
        if (value.contains("healthy_payload")) {
            fixture.healthy_payload_json = value.at("healthy_payload").dump();
        } else {
            fixture.healthy_payload_json.clear();
        }
        for (const auto& item : value.at("cases")) {
            if (!item.is_object()) {
                return Result<CertificationFaultFixture>::Error(sdk_status(
                    ErrorCode::kSchemaViolation,
                    "certification fault case must be a JSON object",
                    "certification_fault_fixture.cases",
                    "Regenerate the fixture with the OpenOcean SDK."));
            }
            CertificationFaultCase fault;
            fault.id = item.value("id", std::string{});
            fault.kind = certification_fault_kind_from_string(
                item.value("kind", std::string{}));
            fault.payload_json = item.contains("payload")
                ? item.at("payload").dump() : std::string{};
            fault.timeout_ms = item.value("timeout_ms", std::uint64_t{0});
            fault.max_message_bytes = item.value("max_message_bytes", std::size_t{0});
            fixture.cases.push_back(std::move(fault));
        }
    } catch (const nlohmann::json::exception& exception) {
        return Result<CertificationFaultFixture>::Error(sdk_status(
            ErrorCode::kSchemaViolation,
            "certification fault fixture field type is invalid: " +
                std::string(exception.what()),
            "certification_fault_fixture",
            "Regenerate the fixture with the OpenOcean SDK."));
    }

    const auto validation = validate_certification_fault_fixture(fixture);
    if (!validation.ok()) {
        return Result<CertificationFaultFixture>::Error(validation_status(
            validation, "certification fault fixture failed validation",
            "certification_fault_fixture"));
    }
    return Result<CertificationFaultFixture>::Ok(std::move(fixture));
}

std::string_view to_string(SdkLogLevel level) noexcept {
    switch (level) {
    case SdkLogLevel::kTrace:
        return "trace";
    case SdkLogLevel::kDebug:
        return "debug";
    case SdkLogLevel::kInfo:
        return "info";
    case SdkLogLevel::kWarning:
        return "warning";
    case SdkLogLevel::kError:
        return "error";
    case SdkLogLevel::kUnknown:
        return "unknown";
    }
    return "unknown";
}

SdkLogLevel sdk_log_level_from_string(std::string_view text) noexcept {
    if (text == "trace") return SdkLogLevel::kTrace;
    if (text == "debug") return SdkLogLevel::kDebug;
    if (text == "info") return SdkLogLevel::kInfo;
    if (text == "warning") return SdkLogLevel::kWarning;
    if (text == "error") return SdkLogLevel::kError;
    return SdkLogLevel::kUnknown;
}

bool PluginStubDescriptor::operator==(const PluginStubDescriptor& rhs) const noexcept {
    return target == rhs.target
        && name == rhs.name
        && plugin_id == rhs.plugin_id
        && plugin_version == rhs.plugin_version
        && manifest_node_id == rhs.manifest_node_id
        && schema_id == rhs.schema_id
        && schema_version == rhs.schema_version
        && entrypoint == rhs.entrypoint
        && transport == rhs.transport
        && protocol == rhs.protocol
        && body_json == rhs.body_json
        && field_order == rhs.field_order
        && requires_shared_artifacts == rhs.requires_shared_artifacts;
}

bool GeneratedFile::operator==(const GeneratedFile& rhs) const noexcept {
    return kind == rhs.kind &&
           rel_string(relative_path) == rel_string(rhs.relative_path) &&
           content == rhs.content;
}

bool SdkLogOptions::operator==(const SdkLogOptions& rhs) const noexcept {
    return enabled == rhs.enabled
        && minimum_level == rhs.minimum_level
        && capture_stdout == rhs.capture_stdout
        && capture_stderr == rhs.capture_stderr
        && include_payload_summary == rhs.include_payload_summary
        && include_artifact_summary == rhs.include_artifact_summary
        && max_bytes_per_run == rhs.max_bytes_per_run
        && rel_string(relative_log_path) == rel_string(rhs.relative_log_path)
        && attributes == rhs.attributes;
}

SdkPayloadBuilder::SdkPayloadBuilder(std::string schema_id,
                                     std::string schema_version) {
    spec_.schema_id = std::move(schema_id);
    spec_.schema_version = std::move(schema_version);
}

SdkPayloadBuilder& SdkPayloadBuilder::description(std::string value) {
    spec_.description = std::move(value);
    return *this;
}

SdkPayloadBuilder& SdkPayloadBuilder::field(EditorFieldSpec spec) {
    if (spec.display_name.empty()) spec.display_name = spec.id;
    spec_.fields.push_back(std::move(spec));
    return *this;
}

SdkPayloadBuilder& SdkPayloadBuilder::field(std::string id,
                                            contracts::PayloadValueType type,
                                            bool required,
                                            std::size_t display_order) {
    EditorFieldSpec spec;
    spec.id = std::move(id);
    spec.display_name = spec.id;
    spec.type = type;
    spec.required = required;
    spec.display_order = display_order;
    return field(std::move(spec));
}

EditorPayloadSpec SdkPayloadBuilder::build() const {
    return spec_;
}

EditorPayloadSpec opaque_json_payload(std::string schema_id,
                                      std::string schema_version,
                                      std::string field_id,
                                      std::string description) {
    EditorFieldSpec payload;
    payload.id = field_id.empty() ? "payload" : std::move(field_id);
    payload.display_name = payload.id;
    payload.type = contracts::PayloadValueType::kJson;
    payload.required = true;
    payload.description = description.empty()
        ? "Opaque JSON payload owned by the plugin."
        : std::move(description);
    payload.semantic_tags = {"openocean.sdk.payload_mode:opaque_json"};
    payload.display_order = 1;

    SdkPayloadBuilder builder(std::move(schema_id), std::move(schema_version));
    builder.description(payload.description);
    builder.field(std::move(payload));
    return builder.build();
}

EditorPayloadSpec artifact_payload(std::string schema_id,
                                   std::string schema_version,
                                   std::string field_id,
                                   std::string description) {
    EditorFieldSpec artifact;
    artifact.id = field_id.empty() ? "artifact" : std::move(field_id);
    artifact.display_name = artifact.id;
    artifact.type = contracts::PayloadValueType::kArtifactRef;
    artifact.required = true;
    artifact.description = description.empty()
        ? "ArtifactDescriptor payload for large or externally materialized data."
        : std::move(description);
    artifact.semantic_tags = {"openocean.sdk.payload_mode:artifact"};
    artifact.display_order = 1;

    SdkPayloadBuilder builder(std::move(schema_id), std::move(schema_version));
    builder.description(artifact.description);
    builder.field(std::move(artifact));
    return builder.build();
}

SdkNodeBuilder::SdkNodeBuilder(std::string id, std::string display_name) {
    spec_.id = std::move(id);
    spec_.display_name = std::move(display_name);
    spec_.input_modes.clear();
    spec_.streaming_modes.clear();
}

SdkNodeBuilder& SdkNodeBuilder::parameter_schema(std::string schema_id) {
    spec_.parameter_schema_ids.push_back(std::move(schema_id));
    return *this;
}

SdkNodeBuilder& SdkNodeBuilder::input_schema(std::string schema_id) {
    spec_.input_schema_ids.push_back(std::move(schema_id));
    return *this;
}

SdkNodeBuilder& SdkNodeBuilder::output_schema(std::string schema_id) {
    spec_.output_schema_ids.push_back(std::move(schema_id));
    return *this;
}

SdkNodeBuilder& SdkNodeBuilder::input_mode(InputMode mode) {
    spec_.input_modes.push_back(mode);
    return *this;
}

SdkNodeBuilder& SdkNodeBuilder::streaming_mode(StreamingMode mode) {
    spec_.streaming_modes.push_back(mode);
    return *this;
}

EditorNodeSpec SdkNodeBuilder::build() const {
    return spec_;
}

PluginSdkBuilder::PluginSdkBuilder(std::string plugin_id,
                                   std::string name,
                                   std::string version) {
    spec_.plugin_id = std::move(plugin_id);
    spec_.name = std::move(name);
    spec_.version = std::move(version);
}

PluginSdkBuilder& PluginSdkBuilder::abi_version(std::string value) {
    spec_.abi_version = std::move(value);
    return *this;
}

PluginSdkBuilder& PluginSdkBuilder::runtime_requirement(RuntimeRequirement requirement) {
    spec_.runtime_requirements.push_back(std::move(requirement));
    return *this;
}

PluginSdkBuilder& PluginSdkBuilder::payload(EditorPayloadSpec payload) {
    spec_.payloads.push_back(std::move(payload));
    return *this;
}

PluginSdkBuilder& PluginSdkBuilder::node(EditorNodeSpec node) {
    spec_.nodes.push_back(std::move(node));
    return *this;
}

EditorPluginSpec PluginSdkBuilder::build() const {
    return spec_;
}

InterfaceBindBuilder::InterfaceBindBuilder(std::string plugin_id,
                                           std::string name,
                                           std::string version) {
    spec_.plugin_id = std::move(plugin_id);
    spec_.name = std::move(name);
    spec_.version = std::move(version);
    spec_.abi_version = "m20-sdk";
}

InterfaceBindBuilder& InterfaceBindBuilder::abi_version(std::string value) {
    spec_.abi_version = std::move(value);
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::runtime_requirement(
    RuntimeRequirement requirement) {
    spec_.runtime_requirements.push_back(std::move(requirement));
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::payload(EditorPayloadSpec payload) {
    spec_.payloads.push_back(std::move(payload));
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::opaque_json_payload(
    std::string schema_id,
    std::string schema_version,
    std::string field_id,
    std::string description) {
    return payload(openocean::plugin::opaque_json_payload(std::move(schema_id),
                                                          std::move(schema_version),
                                                          std::move(field_id),
                                                          std::move(description)));
}

InterfaceBindBuilder& InterfaceBindBuilder::artifact_payload(
    std::string schema_id,
    std::string schema_version,
    std::string field_id,
    std::string description) {
    return payload(openocean::plugin::artifact_payload(std::move(schema_id),
                                                       std::move(schema_version),
                                                       std::move(field_id),
                                                       std::move(description)));
}

InterfaceBindBuilder& InterfaceBindBuilder::node(EditorNodeSpec node) {
    spec_.nodes.push_back(std::move(node));
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::executor_kind(SdkExecutorKind kind) {
    executor_kind_ = kind;
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::command_entrypoint(std::string value) {
    command_entrypoint_ = std::move(value);
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::shared_artifact_capability(bool enabled) {
    shared_artifacts_ = enabled;
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::sdk_log(SdkLogOptions options) {
    sdk_log_ = std::move(options);
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::license_text(std::string value) {
    license_text_ = std::move(value);
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::certification_fault_fixture(
    CertificationFaultFixture fixture) {
    certification_fault_fixture_ = std::move(fixture);
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::node_role(std::string node_id,
                                                       PluginNodeRole role) {
    const auto it = std::find_if(package_nodes_.begin(), package_nodes_.end(),
        [&](const auto& item) { return item.node_id == node_id; });
    if (it == package_nodes_.end()) {
        package_nodes_.push_back(PackageNodeContract{std::move(node_id), role, std::nullopt});
    } else {
        it->role = role;
        if (role != PluginNodeRole::kAdapter) it->adapter.reset();
    }
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::node_activation_mode(
    std::string node_id, PluginNodeActivationMode mode) {
    const auto it = std::find_if(package_nodes_.begin(), package_nodes_.end(),
        [&](const auto& item) { return item.node_id == node_id; });
    if (it == package_nodes_.end()) {
        package_nodes_.push_back(PackageNodeContract{
            std::move(node_id), PluginNodeRole::kAlgorithm, std::nullopt, mode});
    } else {
        it->activation_mode = mode;
    }
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::exec_outcome(
    std::string node_id,
    std::string outcome_id,
    std::string display_name,
    blueprint::ExecOutcomeClass outcome_class,
    bool terminal_allowed) {
    auto it = std::find_if(package_nodes_.begin(), package_nodes_.end(),
        [&](const auto& item) { return item.node_id == node_id; });
    if (it == package_nodes_.end()) {
        package_nodes_.push_back(PackageNodeContract{
            std::move(node_id), PluginNodeRole::kAlgorithm, std::nullopt,
            PluginNodeActivationMode::kExecAction, {}});
        it = std::prev(package_nodes_.end());
    }
    it->activation_mode = PluginNodeActivationMode::kExecAction;
    const auto existing = std::find_if(
        it->exec_outcomes.begin(), it->exec_outcomes.end(),
        [&](const PluginExecOutcomeContract& outcome) {
            return outcome.outcome_id == outcome_id;
        });
    PluginExecOutcomeContract outcome{std::move(outcome_id), std::move(display_name),
                                      outcome_class, terminal_allowed};
    if (existing == it->exec_outcomes.end()) {
        it->exec_outcomes.push_back(std::move(outcome));
    } else {
        *existing = std::move(outcome);
    }
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::adapter_contract(
    std::string node_id, AdapterContract contract) {
    const auto it = std::find_if(package_nodes_.begin(), package_nodes_.end(),
        [&](const auto& item) { return item.node_id == node_id; });
    if (it == package_nodes_.end()) {
        package_nodes_.push_back(PackageNodeContract{
            std::move(node_id), PluginNodeRole::kAdapter, std::move(contract)});
    } else {
        it->role = PluginNodeRole::kAdapter;
        it->adapter = std::move(contract);
    }
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::native_worker(
    std::filesystem::path source_executable, std::string package_entrypoint) {
    executor_kind_ = SdkExecutorKind::kProcessWorker;
    shared_artifacts_ = true;
    package_execution_.kind = PackageExecutionKind::kNativeWorker;
    package_execution_.source_executable = std::move(source_executable);
    if (package_entrypoint.empty()) {
        package_entrypoint = rel_string(std::filesystem::path("runtime") /
                                        package_execution_.source_executable.filename());
    }
    package_execution_.entrypoint = std::move(package_entrypoint);
    command_entrypoint_ = io::path_to_utf8(package_execution_.source_executable);
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::generic_cli(
    std::filesystem::path source_executable,
    GenericCliMapping mapping,
    std::string package_entrypoint) {
    executor_kind_ = SdkExecutorKind::kCommandExecutable;
    shared_artifacts_ = false;
    package_execution_.kind = PackageExecutionKind::kGenericCli;
    package_execution_.source_executable = std::move(source_executable);
    package_execution_.cli = std::move(mapping);
    if (package_entrypoint.empty()) {
        package_entrypoint = rel_string(std::filesystem::path("runtime") /
                                        package_execution_.source_executable.filename());
    }
    package_execution_.entrypoint = std::move(package_entrypoint);
    command_entrypoint_ = io::path_to_utf8(package_execution_.source_executable);
    return *this;
}

EditorPluginSpec InterfaceBindBuilder::build_spec() const {
    return spec_;
}

PluginSdkPackage InterfaceBindBuilder::build_package() const {
    auto package = build_sdk_package_from_spec(spec_,
                                               executor_kind_,
                                               command_entrypoint_,
                                               shared_artifacts_,
                                               sdk_log_);
    package.certification_fault_fixture = certification_fault_fixture_;
    package.license_text = license_text_;
    if (package.certification_fault_fixture.has_value()) {
        package.stubs.validation.merge(validate_certification_fault_fixture(
            *package.certification_fault_fixture));
    }
    return package;
}

PluginPackageSpec InterfaceBindBuilder::build_package_spec() const {
    PluginPackageSpec out;
    out.plugin = build_package();
    out.nodes = package_nodes_;
    if (out.nodes.empty()) {
        for (const auto& node_contract : spec_.nodes) {
            out.nodes.push_back(PackageNodeContract{
                node_contract.id, PluginNodeRole::kAlgorithm, std::nullopt});
        }
    }
    for (auto& node_contract : out.nodes) {
        if (node_contract.activation_mode != PluginNodeActivationMode::kExecAction) {
            node_contract.exec_outcomes.clear();
            continue;
        }
        const auto ensure_outcome = [&](PluginExecOutcomeContract required,
                                        std::size_t position) {
            // Explicit declarations own both their ID and semantic class. Never
            // overwrite a success named "failed" while supplying defaults.
            const auto found = std::find_if(
                node_contract.exec_outcomes.begin(), node_contract.exec_outcomes.end(),
                [&](const PluginExecOutcomeContract& existing) {
                    return existing.outcome_class == required.outcome_class ||
                           existing.outcome_id == required.outcome_id;
                });
            if (found != node_contract.exec_outcomes.end()) return;
            node_contract.exec_outcomes.insert(
                node_contract.exec_outcomes.begin() +
                    static_cast<std::ptrdiff_t>(
                        std::min(position, node_contract.exec_outcomes.size())),
                std::move(required));
        };
        ensure_outcome({"done", "Done", blueprint::ExecOutcomeClass::kSuccess, true}, 0);
        ensure_outcome({"failed", "Failed", blueprint::ExecOutcomeClass::kFailure, false}, 1);
    }
    out.execution = package_execution_;
    return out;
}

std::string_view to_string(PluginNodeRole role) noexcept {
    switch (role) {
    case PluginNodeRole::kAlgorithm: return "algorithm";
    case PluginNodeRole::kAdapter: return "adapter";
    case PluginNodeRole::kSource: return "source";
    case PluginNodeRole::kSink: return "sink";
    case PluginNodeRole::kVisualization: return "visualization";
    case PluginNodeRole::kUnknown: return "unknown";
    }
    return "unknown";
}

PluginNodeRole plugin_node_role_from_string(std::string_view text) noexcept {
    if (text == "algorithm") return PluginNodeRole::kAlgorithm;
    if (text == "adapter") return PluginNodeRole::kAdapter;
    if (text == "source") return PluginNodeRole::kSource;
    if (text == "sink") return PluginNodeRole::kSink;
    if (text == "visualization") return PluginNodeRole::kVisualization;
    return PluginNodeRole::kUnknown;
}

std::string_view to_string(PluginNodeActivationMode mode) noexcept {
    switch (mode) {
    case PluginNodeActivationMode::kExecAction: return "exec_action";
    case PluginNodeActivationMode::kPureData: return "pure_data";
    case PluginNodeActivationMode::kUnknown: return "unknown";
    }
    return "unknown";
}

PluginNodeActivationMode plugin_node_activation_mode_from_string(
    std::string_view text) noexcept {
    if (text == "exec_action") return PluginNodeActivationMode::kExecAction;
    if (text == "pure_data") return PluginNodeActivationMode::kPureData;
    return PluginNodeActivationMode::kUnknown;
}

std::string_view to_string(PackageExecutionKind kind) noexcept {
    switch (kind) {
    case PackageExecutionKind::kNativeWorker: return "native_worker";
    case PackageExecutionKind::kGenericCli: return "generic_cli";
    case PackageExecutionKind::kBlueprintProgram: return "blueprint_program";
    case PackageExecutionKind::kUnknown: return "unknown";
    }
    return "unknown";
}

PackageExecutionKind package_execution_kind_from_string(std::string_view text) noexcept {
    if (text == "native_worker") return PackageExecutionKind::kNativeWorker;
    if (text == "generic_cli") return PackageExecutionKind::kGenericCli;
    if (text == "blueprint_program") return PackageExecutionKind::kBlueprintProgram;
    return PackageExecutionKind::kUnknown;
}

std::string_view to_string(CompositePortDirection direction) noexcept {
    switch (direction) {
    case CompositePortDirection::kInput: return "input";
    case CompositePortDirection::kOutput: return "output";
    case CompositePortDirection::kUnknown: return "unknown";
    }
    return "unknown";
}

CompositePortDirection composite_port_direction_from_string(
    std::string_view text) noexcept {
    if (text == "input") return CompositePortDirection::kInput;
    if (text == "output") return CompositePortDirection::kOutput;
    return CompositePortDirection::kUnknown;
}

std::string_view to_string(CompositePortKind kind) noexcept {
    switch (kind) {
    case CompositePortKind::kData: return "data";
    case CompositePortKind::kExec: return "exec";
    case CompositePortKind::kEvent: return "event";
    case CompositePortKind::kUnknown: return "unknown";
    }
    return "unknown";
}

CompositePortKind composite_port_kind_from_string(std::string_view text) noexcept {
    if (text == "data") return CompositePortKind::kData;
    if (text == "exec") return CompositePortKind::kExec;
    if (text == "event") return CompositePortKind::kEvent;
    return CompositePortKind::kUnknown;
}

namespace {

[[nodiscard]] bool valid_digest(std::string_view value) noexcept {
    if (value.starts_with("xxh256:")) value.remove_prefix(7U);
    return value.size() == 64U && std::all_of(value.begin(), value.end(), [](char ch) {
        return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
    });
}

[[nodiscard]] std::optional<std::string> runtime_path_key(std::string_view value) {
    const auto path = io::path_from_utf8(value);
    if (unsafe_relative_path(path) || !value.starts_with("runtime/") ||
        value.find('\\') != std::string_view::npos ||
        value.find(':') != std::string_view::npos ||
        value != rel_string(path.lexically_normal())) return std::nullopt;
    std::string key(value);
    std::transform(key.begin(), key.end(), key.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return key;
}

[[nodiscard]] OrderedJson composite_binding_json(
    const CompositePublicPortBinding& binding) {
    return OrderedJson{{"public_pin_id", binding.public_pin_id},
                       {"direction", owned(to_string(binding.direction))},
                       {"kind", owned(to_string(binding.kind))},
                       {"schema_id", binding.schema_id},
                       {"type_id", binding.type_id},
                       {"internal_asset_id", binding.internal_asset_id},
                       {"internal_node_id", binding.internal_node_id},
                       {"internal_pin_id", binding.internal_pin_id},
                       {"field_path", binding.field_path}};
}

[[nodiscard]] CompositePublicPortBinding composite_binding_from_json(
    const OrderedJson& json) {
    CompositePublicPortBinding binding;
    binding.public_pin_id = json.value("public_pin_id", "");
    binding.direction = composite_port_direction_from_string(
        json.value("direction", ""));
    binding.kind = composite_port_kind_from_string(json.value("kind", ""));
    binding.schema_id = json.value("schema_id", "");
    binding.type_id = json.value("type_id", "");
    binding.internal_asset_id = json.value("internal_asset_id", "");
    binding.internal_node_id = json.value("internal_node_id", "");
    binding.internal_pin_id = json.value("internal_pin_id", "");
    binding.field_path = json.value("field_path", "");
    return binding;
}

[[nodiscard]] OrderedJson dependency_json(const PluginDependencySpec& dependency) {
    return OrderedJson{{"plugin_id", dependency.plugin_id},
                       {"version", dependency.version},
                       {"package_digest", dependency.package_digest},
                       {"interface_hash", dependency.interface_hash}};
}

[[nodiscard]] PluginDependencySpec dependency_from_json(const OrderedJson& json) {
    return PluginDependencySpec{json.value("plugin_id", ""),
                                json.value("version", ""),
                                json.value("package_digest", ""),
                                json.value("interface_hash", "")};
}

[[nodiscard]] OrderedJson composite_asset_json(const CompositeAssetSpec& asset) {
    return OrderedJson{{"asset_path", asset.asset_path},
                       {"asset_id", asset.asset_id},
                       {"asset_type", asset.asset_type},
                       {"content_digest", asset.content_digest},
                       {"execution_digest", asset.execution_digest}};
}

[[nodiscard]] CompositeAssetSpec composite_asset_from_json(const OrderedJson& json) {
    return CompositeAssetSpec{json.value("asset_path", ""),
                              json.value("asset_id", ""),
                              json.value("asset_type", ""),
                              json.value("content_digest", ""),
                              json.value("execution_digest", "")};
}

[[nodiscard]] OrderedJson composite_program_json(const CompositeProgramSpec& composite) {
    OrderedJson json{{"root_asset_path", composite.root_asset_path},
                     {"root_asset_id", composite.root_asset_id},
                     {"content_digest", composite.content_digest},
                     {"execution_digest", composite.execution_digest},
                     {"max_call_depth", composite.max_call_depth},
                     {"assets", OrderedJson::array()},
                     {"public_bindings", OrderedJson::array()},
                     {"dependencies", OrderedJson::array()}};
    for (const auto& asset : composite.assets) {
        json["assets"].push_back(composite_asset_json(asset));
    }
    for (const auto& binding : composite.public_bindings) {
        json["public_bindings"].push_back(composite_binding_json(binding));
    }
    for (const auto& dependency : composite.dependencies) {
        json["dependencies"].push_back(dependency_json(dependency));
    }
    return json;
}

[[nodiscard]] CompositeProgramSpec composite_program_from_json(
    const OrderedJson& json) {
    CompositeProgramSpec composite;
    composite.root_asset_path = json.value("root_asset_path", "");
    composite.root_asset_id = json.value("root_asset_id", "");
    composite.content_digest = json.value("content_digest", "");
    composite.execution_digest = json.value("execution_digest", "");
    composite.max_call_depth = json.value("max_call_depth", std::uint32_t{64});
    for (const auto& item : json.value("assets", OrderedJson::array())) {
        composite.assets.push_back(composite_asset_from_json(item));
    }
    for (const auto& item : json.value("public_bindings", OrderedJson::array())) {
        composite.public_bindings.push_back(composite_binding_from_json(item));
    }
    for (const auto& item : json.value("dependencies", OrderedJson::array())) {
        composite.dependencies.push_back(dependency_from_json(item));
    }
    return composite;
}

[[nodiscard]] OrderedJson package_field_json(const EditorFieldSpec& field) {
    OrderedJson json{{"id", field.id},
                     {"display_name", field.display_name},
                     {"type", owned(contracts::to_string(field.type))},
                     {"required", field.required},
                     {"default_value", field.default_value},
                     {"unit", field.unit},
                     {"enum_values", field.enum_values},
                     {"shape", field.shape},
                     {"semantic_tags", field.semantic_tags},
                     {"description", field.description},
                     {"display_order", field.display_order},
                     {"group", field.group},
                     {"parent_path", field.parent_path},
                     {"visibility", field.visibility},
                     {"importance", std::string(to_string(field.importance))},
                     {"widget", field.widget},
                     {"connectable", field.connectable}};
    json["min"] = field.min.has_value() ? OrderedJson(*field.min) : OrderedJson(nullptr);
    json["max"] = field.max.has_value() ? OrderedJson(*field.max) : OrderedJson(nullptr);
    return json;
}

[[nodiscard]] EditorFieldSpec package_field_from_json(const OrderedJson& json) {
    EditorFieldSpec field;
    field.id = json.value("id", "");
    field.display_name = json.value("display_name", field.id);
    field.type = contracts::payload_value_type_from_string(json.value("type", ""));
    field.required = json.value("required", false);
    field.default_value = json.value("default_value", "");
    field.unit = json.value("unit", "");
    if (json.contains("min") && json["min"].is_number()) field.min = json["min"].get<double>();
    if (json.contains("max") && json["max"].is_number()) field.max = json["max"].get<double>();
    field.enum_values = json.value("enum_values", std::vector<std::string>{});
    field.shape = json.value("shape", std::vector<int>{});
    field.semantic_tags = json.value("semantic_tags", std::vector<std::string>{});
    field.description = json.value("description", "");
    field.display_order = json.value("display_order", std::size_t{0});
    field.group = json.value("group", "");
    field.parent_path = json.value("parent_path", "");
    field.visibility = json.value("visibility", "normal");
    field.importance = editor_field_importance_from_string(
        json.value("importance", field.visibility));
    field.widget = json.value("widget", "");
    field.connectable = json.value("connectable", true);
    return field;
}

[[nodiscard]] OrderedJson package_group_json(const EditorFieldGroupSpec& group) {
    return OrderedJson{{"path", group.path},
                       {"parent_path", group.parent_path},
                       {"display_name", group.display_name},
                       {"display_order", group.display_order},
                       {"importance", std::string(to_string(group.importance))},
                       {"expansion", std::string(to_string(group.expansion))},
                       {"description", group.description}};
}

[[nodiscard]] EditorFieldGroupSpec package_group_from_json(const OrderedJson& json) {
    EditorFieldGroupSpec group;
    group.path = json.value("path", "");
    group.parent_path = json.value("parent_path", "");
    group.display_name = json.value("display_name", group.path);
    group.display_order = json.value("display_order", std::size_t{0});
    group.importance = editor_field_importance_from_string(
        json.value("importance", "normal"));
    group.expansion = editor_group_expansion_from_string(
        json.value("expansion", "auto"));
    group.description = json.value("description", "");
    return group;
}

[[nodiscard]] OrderedJson editor_spec_json(const EditorPluginSpec& spec) {
    OrderedJson json{{"plugin_id", spec.plugin_id},
                     {"name", spec.name},
                     {"version", spec.version},
                     {"abi_version", spec.abi_version},
                     {"runtime_requirements", OrderedJson::array()},
                     {"payloads", OrderedJson::array()},
                     {"nodes", OrderedJson::array()}};
    for (const auto& requirement : spec.runtime_requirements) {
        json["runtime_requirements"].push_back(OrderedJson{
            {"name", requirement.name},
            {"version_constraint", requirement.version_constraint},
        });
    }
    for (const auto& payload : spec.payloads) {
        OrderedJson item{{"schema_id", payload.schema_id},
                         {"schema_version", payload.schema_version},
                         {"description", payload.description},
                         {"fields", OrderedJson::array()},
                         {"groups", OrderedJson::array()}};
        for (const auto& field : payload.fields) item["fields"].push_back(package_field_json(field));
        for (const auto& group : payload.groups) item["groups"].push_back(package_group_json(group));
        json["payloads"].push_back(std::move(item));
    }
    for (const auto& node : spec.nodes) {
        NodeManifest manifest;
        manifest.id = node.id;
        manifest.display_name = node.display_name;
        manifest.parameter_schemas = node.parameter_schema_ids;
        manifest.input_schemas = node.input_schema_ids;
        manifest.output_schemas = node.output_schema_ids;
        manifest.input_modes = node.input_modes;
        manifest.streaming_modes = node.streaming_modes;
        nlohmann::json node_json = manifest;
        json["nodes"].push_back(OrderedJson::parse(node_json.dump()));
    }
    return json;
}

[[nodiscard]] EditorPluginSpec editor_spec_from_json(const OrderedJson& json) {
    EditorPluginSpec spec;
    spec.plugin_id = json.value("plugin_id", "");
    spec.name = json.value("name", "");
    spec.version = json.value("version", "");
    spec.abi_version = json.value("abi_version", "");
    for (const auto& requirement : json.value("runtime_requirements", OrderedJson::array())) {
        spec.runtime_requirements.push_back(RuntimeRequirement{
            requirement.value("name", ""),
            requirement.value("version_constraint", ""),
        });
    }
    for (const auto& item : json.value("payloads", OrderedJson::array())) {
        EditorPayloadSpec payload;
        payload.schema_id = item.value("schema_id", "");
        payload.schema_version = item.value("schema_version", "");
        payload.description = item.value("description", "");
        for (const auto& field : item.value("fields", OrderedJson::array())) {
            payload.fields.push_back(package_field_from_json(field));
        }
        for (const auto& group : item.value("groups", OrderedJson::array())) {
            payload.groups.push_back(package_group_from_json(group));
        }
        spec.payloads.push_back(std::move(payload));
    }
    for (const auto& item : json.value("nodes", OrderedJson::array())) {
        NodeManifest manifest = item.get<NodeManifest>();
        EditorNodeSpec node;
        node.id = manifest.id;
        node.display_name = manifest.display_name;
        node.parameter_schema_ids = manifest.parameter_schemas;
        node.input_schema_ids = manifest.input_schemas;
        node.output_schema_ids = manifest.output_schemas;
        node.input_modes = manifest.input_modes;
        node.streaming_modes = manifest.streaming_modes;
        spec.nodes.push_back(std::move(node));
    }
    return spec;
}

}  // namespace

Result<PackageRuntimeFile> lock_package_runtime_file(
    const std::filesystem::path& source, std::string relative_path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(source, ec);
    if (!runtime_path_key(relative_path) || contains_nul(io::path_to_utf8(source)) ||
        ec || size > 2ULL * 1024ULL * 1024ULL * 1024ULL) {
        return Result<PackageRuntimeFile>::Error(sdk_status(
            ErrorCode::kInvalidArgument, "Runtime file is missing or exceeds the 2 GiB limit",
            "execution.runtime_files", "Regenerate the explicit runtime dependency lock."));
    }
    std::ifstream input(source, std::ios::binary);
    std::string content(static_cast<std::size_t>(size), '\0');
    if (!input.read(content.data(), static_cast<std::streamsize>(size)) ||
        input.peek() != std::char_traits<char>::eof()) return Result<PackageRuntimeFile>::Error(sdk_status(
        ErrorCode::kIoError, "Cannot read stable runtime file", "execution.runtime_files", "Regenerate the explicit runtime dependency lock."));
    const auto digest = digest_text(content);
    return Result<PackageRuntimeFile>::Ok(PackageRuntimeFile{source, std::move(relative_path), digest});
}

Result<std::vector<GeneratedFile>> read_package_runtime_files(const PackageExecutionSpec& execution) {
    std::vector<GeneratedFile> files;
    std::uint64_t total = 0;
    std::set<std::string> paths;
    if (execution.runtime_files.size() > 256U) return Result<std::vector<GeneratedFile>>::Error(sdk_status(
        ErrorCode::kInvalidArgument, "Runtime closure exceeds 256 files", "execution.runtime_files", "Reduce the explicit closure."));
    for (const auto& file : execution.runtime_files) {
        const auto key = runtime_path_key(file.relative_path);
        if (!key || !paths.insert(*key).second ||
            !file.digest.starts_with("xxh256:") || !valid_digest(file.digest)) {
            return Result<std::vector<GeneratedFile>>::Error(sdk_status(ErrorCode::kInvalidArgument,
                "Invalid explicit runtime file path or digest", "execution.runtime_files", "Regenerate the explicit runtime dependency lock."));
        }
        std::error_code ec;
        const auto size = std::filesystem::file_size(file.source_path, ec);
        constexpr auto limit = 2ULL * 1024ULL * 1024ULL * 1024ULL;
        if (contains_nul(io::path_to_utf8(file.source_path)) || ec || size > limit - total) return Result<std::vector<GeneratedFile>>::Error(sdk_status(
            ErrorCode::kInvalidArgument, "Runtime closure is missing a file or exceeds 2 GiB",
            "execution.runtime_files", "Regenerate the explicit runtime dependency lock."));
        total += size;
        std::ifstream input(file.source_path, std::ios::binary);
        std::string content(static_cast<std::size_t>(size), '\0');
        if (!input.read(content.data(), static_cast<std::streamsize>(size)) ||
            input.peek() != std::char_traits<char>::eof() || digest_text(content) != file.digest) {
            return Result<std::vector<GeneratedFile>>::Error(sdk_status(
                ErrorCode::kInvalidArgument, "Runtime file digest mismatch: " + file.relative_path,
                "execution.runtime_files", "Regenerate the explicit runtime dependency lock."));
        }
        files.push_back(GeneratedFile{GeneratedFileKind::kRuntimeBinary,
            io::path_from_utf8(file.relative_path), std::move(content)});
    }
    return Result<std::vector<GeneratedFile>>::Ok(std::move(files));
}

contracts::ContractValidationResult validate_plugin_package_spec(
    const PluginPackageSpec& spec) {
    contracts::ContractValidationResult result;
    if (spec.format != kPluginPackageSpecFormat &&
        spec.format != kPluginPackageSpecV2Format) {
        add_error(result, "package_spec.format", "unsupported package spec format", "format");
    }
    result.merge(validate_editor_plugin_spec(spec.plugin.spec));
    std::set<std::string> runtime_paths;
    bool has_entrypoint = spec.execution.runtime_files.empty();
    if (spec.execution.runtime_files.size() > 256U ||
        (spec.execution.kind == PackageExecutionKind::kBlueprintProgram && !spec.execution.runtime_files.empty())) {
        add_error(result, "package_spec.runtime_files", "Runtime closure must contain at most 256 files and belongs to process execution", "execution.runtime_files");
    }
    for (const auto& file : spec.execution.runtime_files) {
        const auto key = runtime_path_key(file.relative_path);
        if (!key || !runtime_paths.insert(*key).second ||
            !file.digest.starts_with("xxh256:") || !valid_digest(file.digest)) {
            add_error(result, "package_spec.runtime_file", "Runtime file requires a unique safe runtime path and canonical content digest", "execution.runtime_files");
        }
        has_entrypoint = has_entrypoint || file.relative_path == spec.execution.entrypoint;
    }
    if (!has_entrypoint) add_error(result, "package_spec.runtime_entrypoint", "An explicit runtime closure must include the executable entrypoint", "execution.runtime_files");

    if (spec.execution.kind == PackageExecutionKind::kUnknown) {
        add_error(result, "package_spec.execution_kind", "execution kind is required",
                  "execution.kind");
    }
    if (spec.execution.kind != PackageExecutionKind::kBlueprintProgram) {
        const std::filesystem::path entrypoint(spec.execution.entrypoint);
        if (unsafe_relative_path(entrypoint)) {
            add_error(result, "package_spec.entrypoint",
                      "entrypoint must be a safe package-relative path",
                      "execution.entrypoint");
        }
        if (spec.execution.composite.has_value()) {
            add_error(result, "package_spec.composite_execution",
                      "only blueprint_program execution may declare a composite program",
                      "execution.composite");
        }
    } else {
        if (spec.format != kPluginPackageSpecV2Format) {
            add_error(result, "package_spec.composite_format",
                      "blueprint_program requires package spec v2", "format");
        }
        if (!spec.execution.entrypoint.empty()) {
            add_error(result, "package_spec.composite_entrypoint",
                      "blueprint_program must not declare a process entrypoint",
                      "execution.entrypoint");
        }
        if (!spec.execution.composite.has_value()) {
            add_error(result, "package_spec.composite_missing",
                      "blueprint_program requires a composite program contract",
                      "execution.composite");
        } else {
            const auto& composite = *spec.execution.composite;
            const std::filesystem::path asset_path(composite.root_asset_path);
            if (unsafe_relative_path(asset_path) ||
                asset_path.extension() != ".json" ||
                !composite.root_asset_path.ends_with(".oobp.json")) {
                add_error(result, "package_spec.composite_asset_path",
                          "composite root asset must be a safe .oobp.json package path",
                          "execution.composite.root_asset_path");
            }
            if (composite.root_asset_id.empty() || contains_nul(composite.root_asset_id)) {
                add_error(result, "package_spec.composite_asset_id",
                          "composite root asset id is required",
                          "execution.composite.root_asset_id");
            }
            if (!valid_digest(composite.content_digest) ||
                !valid_digest(composite.execution_digest)) {
                add_error(result, "package_spec.composite_digest",
                          "composite content and execution digests must be canonical hashes",
                          "execution.composite");
            }
            if (composite.max_call_depth == 0U || composite.max_call_depth > 64U) {
                add_error(result, "package_spec.composite_call_depth",
                          "composite max_call_depth must be between 1 and 64",
                          "execution.composite.max_call_depth");
            }

            std::set<std::string> asset_paths;
            std::set<std::string> asset_ids;
            bool root_declared = composite.assets.empty();
            for (std::size_t index = 0; index < composite.assets.size(); ++index) {
                const auto& asset = composite.assets[index];
                const auto path = "execution.composite.assets[" +
                                  std::to_string(index) + "]";
                const std::filesystem::path package_path(asset.asset_path);
                if (unsafe_relative_path(package_path) ||
                    !asset.asset_path.ends_with(".oobp.json")) {
                    add_error(result, "package_spec.composite_asset_path",
                              "composite asset must use a safe .oobp.json package path",
                              path + ".asset_path");
                }
                if (asset.asset_id.empty() || contains_nul(asset.asset_id) ||
                    (asset.asset_type != "workflow_blueprint" &&
                     asset.asset_type != "function_blueprint" &&
                     asset.asset_type != "blueprint_interface")) {
                    add_error(result, "package_spec.composite_asset",
                              "composite asset identity or type is invalid", path);
                }
                if (!valid_digest(asset.content_digest) ||
                    !valid_digest(asset.execution_digest)) {
                    add_error(result, "package_spec.composite_asset_digest",
                              "composite asset digests must be canonical hashes", path);
                }
                if (!asset_paths.insert(asset.asset_path).second ||
                    !asset_ids.insert(asset.asset_id).second) {
                    add_error(result, "package_spec.composite_asset_duplicate",
                              "composite asset path and AssetId must be unique", path);
                }
                if (asset.asset_id == composite.root_asset_id) {
                    root_declared = asset.asset_path == composite.root_asset_path &&
                        asset.content_digest == composite.content_digest &&
                        asset.execution_digest == composite.execution_digest;
                }
            }
            if (!root_declared) {
                add_error(result, "package_spec.composite_root_asset",
                          "composite asset list must contain the exact root asset facts",
                          "execution.composite.assets");
            }

            std::set<std::pair<CompositePortDirection, std::string>> public_pins;
            for (std::size_t index = 0; index < composite.public_bindings.size(); ++index) {
                const auto& binding = composite.public_bindings[index];
                const auto path = "execution.composite.public_bindings[" +
                                  std::to_string(index) + "]";
                if (binding.public_pin_id.empty() || contains_nul(binding.public_pin_id) ||
                    binding.direction == CompositePortDirection::kUnknown ||
                    binding.kind == CompositePortKind::kUnknown ||
                    binding.internal_asset_id.empty() || binding.internal_node_id.empty() ||
                    binding.internal_pin_id.empty()) {
                    add_error(result, "package_spec.composite_binding",
                              "composite public binding is incomplete", path);
                }
                if (binding.kind == CompositePortKind::kData &&
                    (binding.schema_id.empty() || binding.type_id.empty())) {
                    add_error(result, "package_spec.composite_binding_type",
                              "composite data binding requires schema_id and type_id", path);
                }
                if (!public_pins.emplace(binding.direction, binding.public_pin_id).second) {
                    add_error(result, "package_spec.composite_binding_duplicate",
                              "composite public pin is declared more than once",
                              path + ".public_pin_id");
                }
            }

            std::set<std::pair<std::string, std::string>> dependencies;
            for (std::size_t index = 0; index < composite.dependencies.size(); ++index) {
                const auto& dependency = composite.dependencies[index];
                const auto path = "execution.composite.dependencies[" +
                                  std::to_string(index) + "]";
                if (dependency.plugin_id.empty() || dependency.version.empty() ||
                    contains_nul(dependency.plugin_id) || contains_nul(dependency.version)) {
                    add_error(result, "package_spec.dependency_identity",
                              "dependency plugin id and exact version are required", path);
                }
                if (!valid_digest(dependency.package_digest) ||
                    !valid_digest(dependency.interface_hash)) {
                    add_error(result, "package_spec.dependency_digest",
                              "dependency package and interface digests must be canonical hashes",
                              path);
                }
                if (!dependencies.emplace(dependency.plugin_id, dependency.version).second) {
                    add_error(result, "package_spec.dependency_duplicate",
                              "dependency id and version are declared more than once", path);
                }
            }
        }
    }
    if (!spec.execution.cli.wrapper_script.empty()) {
        add_error(result, "package_spec.cli_script_forbidden",
                  "arbitrary CLI wrapper scripts are forbidden",
                  "execution.cli.wrapper_script",
                  "Use declarative argv/stdin/file mappings.");
    }
    if (spec.execution.kind == PackageExecutionKind::kGenericCli) {
        if (!spec.execution.cli.stdout_json &&
            spec.execution.cli.output_file_field.empty()) {
            add_error(result, "package_spec.cli_output",
                      "generic CLI must declare stdout JSON or an output file",
                      "execution.cli");
        }
        for (std::size_t i = 0; i < spec.execution.cli.argv_template.size(); ++i) {
            const auto& argument = spec.execution.cli.argv_template[i];
            if (argument.find('\0') != std::string::npos ||
                argument.find("${") != std::string::npos ||
                argument.find("$(") != std::string::npos ||
                argument.find('`') != std::string::npos) {
                add_error(result, "package_spec.cli_argv",
                          "generic CLI argv contains a forbidden script token",
                          "execution.cli.argv_template[" + std::to_string(i) + "]",
                          "Use literal argv and OpenOcean placeholders only.");
            }
        }
    }
    std::set<std::string> manifest_nodes;
    for (const auto& node : spec.plugin.spec.nodes) manifest_nodes.insert(node.id);
    std::set<std::string> declared_nodes;
    for (std::size_t i = 0; i < spec.nodes.size(); ++i) {
        const auto& node = spec.nodes[i];
        const auto path = "nodes[" + std::to_string(i) + "]";
        if (node.node_id.empty() || !manifest_nodes.contains(node.node_id)) {
            add_error(result, "package_spec.node_missing", "node role references an unknown node",
                      path + ".node_id");
        }
        if (!declared_nodes.insert(node.node_id).second) {
            add_error(result, "package_spec.node_duplicate", "node role is declared more than once",
                      path + ".node_id");
        }
        if (node.role == PluginNodeRole::kUnknown) {
            add_error(result, "package_spec.node_role", "node role is required", path + ".role");
        }
        if (node.activation_mode == PluginNodeActivationMode::kUnknown) {
            add_error(result, "package_spec.node_activation_mode",
                      "node activation mode must be exec_action or pure_data",
                      path + ".activation_mode");
        }
        if (node.activation_mode == PluginNodeActivationMode::kExecAction) {
            std::set<std::string> outcome_ids;
            bool has_success = false;
            bool has_failure = false;
            for (std::size_t outcome_index = 0;
                 outcome_index < node.exec_outcomes.size(); ++outcome_index) {
                const auto& outcome = node.exec_outcomes[outcome_index];
                const auto outcome_path = path + ".exec_outcomes[" +
                                          std::to_string(outcome_index) + "]";
                if (outcome.outcome_id.empty() ||
                    !outcome_ids.insert(outcome.outcome_id).second ||
                    outcome.outcome_class == blueprint::ExecOutcomeClass::kNone) {
                    add_error(result, "package_spec.exec_outcome",
                              "exec outcome requires a unique id and semantic class",
                              outcome_path);
                }
                has_success = has_success ||
                    outcome.outcome_class == blueprint::ExecOutcomeClass::kSuccess;
                has_failure = has_failure ||
                    (outcome.outcome_class == blueprint::ExecOutcomeClass::kFailure &&
                     !outcome.terminal_allowed);
                if (outcome.outcome_class == blueprint::ExecOutcomeClass::kFailure &&
                    outcome.terminal_allowed) {
                    add_error(result, "package_spec.failure_outcome_terminal",
                              "failure outcomes cannot silently terminate an activation",
                              outcome_path + ".terminal_allowed");
                }
            }
            if (!has_success || !has_failure) {
                add_error(result, "package_spec.base_exec_outcomes",
                          "exec_action requires success and nonterminal failure outcomes",
                          path + ".exec_outcomes",
                          "Declare explicit success and failure classes independently of outcome IDs.");
            }
        } else if (!node.exec_outcomes.empty()) {
            add_error(result, "package_spec.pure_data_exec_outcomes",
                      "pure_data nodes cannot declare exec outcomes",
                      path + ".exec_outcomes");
        }
        if (node.role == PluginNodeRole::kAdapter && !node.adapter.has_value()) {
            add_error(result, "package_spec.adapter_contract", "adapter role requires a contract",
                      path + ".adapter");
        }
        if (node.adapter.has_value() &&
            (node.adapter->source_schema_id.empty() ||
             node.adapter->target_schema_id.empty())) {
            add_error(result, "package_spec.adapter_schema",
                      "adapter source and target schema ids are required",
                      path + ".adapter",
                      "Declare both sides of the adapter contract explicitly.");
        }
        if (node.role != PluginNodeRole::kAdapter && node.adapter.has_value()) {
            add_error(result, "package_spec.adapter_role", "only adapter nodes may declare adapter contracts",
                      path + ".adapter");
        }
    }
    if (spec.plugin.certification_fault_fixture.has_value()) {
        result.merge(validate_certification_fault_fixture(
            *spec.plugin.certification_fault_fixture));
    }
    if (declared_nodes.size() != manifest_nodes.size()) {
        add_error(result, "package_spec.node_roles_incomplete",
                  "every manifest node must declare exactly one package role", "nodes");
    }
    return result;
}

nlohmann::ordered_json plugin_package_spec_to_json(const PluginPackageSpec& spec) {
    OrderedJson json{{"format", spec.format},
                     {"plugin", editor_spec_json(spec.plugin.spec)},
                     {"license", spec.plugin.license_text},
                     {"nodes", OrderedJson::array()},
                     {"execution", OrderedJson{{"kind", owned(to_string(spec.execution.kind))},
                                                {"entrypoint", spec.execution.entrypoint},
                                                {"source_executable", io::path_to_utf8(spec.execution.source_executable)},
                                                {"timeout_ms", spec.execution.timeout_ms},
                                                {"max_stdout_bytes", spec.execution.max_stdout_bytes},
                                                {"max_stderr_bytes", spec.execution.max_stderr_bytes},
                                                {"cli", OrderedJson{{"argv_template", spec.execution.cli.argv_template},
                                                                    {"stdin_json", spec.execution.cli.stdin_json},
                                                                    {"stdout_json", spec.execution.cli.stdout_json},
                                                                    {"input_artifact_field", spec.execution.cli.input_artifact_field},
                                                                    {"output_file_field", spec.execution.cli.output_file_field}}}}}};
    json["execution"]["runtime_files"] = OrderedJson::array();
    for (const auto& file : spec.execution.runtime_files) {
        json["execution"]["runtime_files"].push_back(OrderedJson{
            {"source_path", io::path_to_utf8(file.source_path)},
            {"relative_path", file.relative_path}, {"digest", file.digest}});
    }
    for (const auto& node : spec.nodes) {
        OrderedJson item{{"node_id", node.node_id},
                         {"role", owned(to_string(node.role))},
                         {"activation_mode", owned(to_string(node.activation_mode))},
                         {"exec_outcomes", OrderedJson::array()}};
        for (const auto& outcome : node.exec_outcomes) {
            item["exec_outcomes"].push_back(OrderedJson{
                {"outcome_id", outcome.outcome_id},
                {"display_name", outcome.display_name},
                {"outcome_class", owned(blueprint::to_string(outcome.outcome_class))},
                {"terminal_allowed", outcome.terminal_allowed},
            });
        }
        const auto& maybe_adapter = node.adapter;
        if (maybe_adapter.has_value()) {
            const auto& adapter = *maybe_adapter;
            item["adapter"] = OrderedJson{{"source_schema_id", adapter.source_schema_id},
                                           {"target_schema_id", adapter.target_schema_id},
                                           {"lossless", adapter.lossless},
                                           {"deterministic", adapter.deterministic},
                                           {"stateful", adapter.stateful},
                                           {"streaming", adapter.streaming}};
        }
        json["nodes"].push_back(std::move(item));
    }
    if (spec.execution.composite.has_value()) {
        json["execution"]["composite"] = composite_program_json(
            *spec.execution.composite);
    }
    if (spec.plugin.certification_fault_fixture.has_value()) {
        json["certification_fault_fixture"] = certification_fault_fixture_to_json(
            *spec.plugin.certification_fault_fixture);
    }
    return json;
}

Result<PluginPackageSpec> plugin_package_spec_from_json(std::string_view text) {
    try {
        const auto json = OrderedJson::parse(text);
        if (!json.is_object()) throw std::runtime_error("package spec root is not an object");
        PluginPackageSpec spec;
        spec.format = json.value("format", "");
        spec.plugin.spec = editor_spec_from_json(json.at("plugin"));
        const auto& execution = json.at("execution");
        spec.execution.kind = package_execution_kind_from_string(execution.value("kind", ""));
        spec.execution.entrypoint = execution.value("entrypoint", "");
        spec.execution.source_executable = io::path_from_utf8(
            execution.value("source_executable", std::string{}));
        for (const auto& file : execution.value("runtime_files", OrderedJson::array())) {
            spec.execution.runtime_files.push_back(PackageRuntimeFile{
                io::path_from_utf8(file.value("source_path", "")),
                file.at("relative_path").get<std::string>(), file.at("digest").get<std::string>()});
        }
        spec.execution.timeout_ms = execution.value("timeout_ms", std::uint64_t{30000});
        spec.execution.max_stdout_bytes = execution.value("max_stdout_bytes", std::size_t{1024ULL * 1024U});
        spec.execution.max_stderr_bytes = execution.value("max_stderr_bytes", std::size_t{256ULL * 1024U});
        const auto cli = execution.value("cli", OrderedJson::object());
        spec.execution.cli.argv_template = cli.value("argv_template", std::vector<std::string>{});
        spec.execution.cli.stdin_json = cli.value("stdin_json", false);
        spec.execution.cli.stdout_json = cli.value("stdout_json", false);
        spec.execution.cli.input_artifact_field = cli.value("input_artifact_field", "");
        spec.execution.cli.output_file_field = cli.value("output_file_field", "");
        spec.execution.cli.wrapper_script = cli.value("wrapper_script", "");
        if (execution.contains("composite") && execution["composite"].is_object()) {
            spec.execution.composite = composite_program_from_json(
                execution["composite"]);
        }
        const auto sdk_kind = spec.execution.kind == PackageExecutionKind::kNativeWorker
            ? SdkExecutorKind::kProcessWorker
            : spec.execution.kind == PackageExecutionKind::kGenericCli
                ? SdkExecutorKind::kCommandExecutable
                : SdkExecutorKind::kInProcessCpp;
        spec.plugin = build_sdk_package_from_spec(spec.plugin.spec, sdk_kind,
                                                  spec.execution.entrypoint,
                                                  spec.execution.kind == PackageExecutionKind::kNativeWorker);
        spec.plugin.license_text = json.value("license", "");
        if (json.contains("certification_fault_fixture")) {
            auto fixture = certification_fault_fixture_from_json(
                json.at("certification_fault_fixture").dump());
            if (fixture.is_error()) {
                return Result<PluginPackageSpec>::Error(fixture.status());
            }
            spec.plugin.certification_fault_fixture = std::move(fixture).value();
        }
        for (const auto& item : json.value("nodes", OrderedJson::array())) {
            PackageNodeContract node;
            node.node_id = item.value("node_id", "");
            node.role = plugin_node_role_from_string(item.value("role", ""));
            node.activation_mode = plugin_node_activation_mode_from_string(
                item.value("activation_mode", "exec_action"));
            node.exec_outcomes.clear();
            if (item.contains("exec_outcomes") && item["exec_outcomes"].is_array()) {
                for (const auto& outcome : item["exec_outcomes"]) {
                    node.exec_outcomes.push_back(PluginExecOutcomeContract{
                        outcome.value("outcome_id", ""),
                        outcome.value("display_name", ""),
                        blueprint::exec_outcome_class_from_string(
                            outcome.value("outcome_class", "none")),
                        outcome.value("terminal_allowed", false),
                    });
                }
            }
            if (item.contains("adapter")) {
                const auto& adapter = item["adapter"];
                node.adapter = AdapterContract{adapter.value("source_schema_id", ""),
                                               adapter.value("target_schema_id", ""),
                                               adapter.value("lossless", false),
                                               adapter.value("deterministic", true),
                                               adapter.value("stateful", false),
                                               adapter.value("streaming", false)};
            }
            spec.nodes.push_back(std::move(node));
        }
        const auto validation = validate_plugin_package_spec(spec);
        if (!validation.ok()) {
            return Result<PluginPackageSpec>::Error(validation_status(
                validation, "plugin package spec validation failed", "package_spec"));
        }
        return Result<PluginPackageSpec>::Ok(std::move(spec));
    } catch (const std::exception& error) {
        return Result<PluginPackageSpec>::Error(sdk_status(
            ErrorCode::kJsonSyntax, std::string("invalid plugin package spec: ") + error.what(),
            "package_spec", "Regenerate the canonical package spec."));
    }
}

contracts::ContractValidationResult validate_stub_package(
    const PluginStubPackage& package) {
    contracts::ContractValidationResult result = package.validation;
    if (package.descriptors.empty()) {
        add_error(result,
                  "OO-SDK-STUB-001",
                  "stub package must contain at least one descriptor",
                  "descriptors",
                  "Generate SDK, Python, or command descriptors before publishing a plugin package.");
        return result;
    }

    std::set<std::string> names;
    for (std::size_t index = 0; index < package.descriptors.size(); ++index) {
        const auto& descriptor = package.descriptors[index];
        const auto base = "descriptors[" + std::to_string(index) + "]";

        if (descriptor.target == PluginStubTarget::kUnknown) {
            add_error(result,
                      "OO-SDK-STUB-002",
                      "stub target is unknown",
                      base + ".target",
                      "Use cpp_sdk, python_pydantic, command_executable, or process_worker.");
        }
        if (descriptor.name.empty()) {
            add_error(result,
                      "OO-SDK-STUB-003",
                      "stub descriptor name is required",
                      base + ".name",
                      "Give every generated stub a stable name.");
        } else if (!names.insert(descriptor.name).second) {
            add_error(result,
                      "OO-SDK-STUB-004",
                      "duplicate stub descriptor name: " + descriptor.name,
                      base + ".name",
                      "Use unique descriptor names inside one package.");
        }
        if (descriptor.plugin_id.empty()) {
            add_error(result,
                      "OO-SDK-STUB-005",
                      "stub descriptor plugin_id is required",
                      base + ".plugin_id",
                      "Copy plugin_id from the exported plugin spec.");
        }
        if (descriptor.plugin_version.empty()) {
            add_error(result,
                      "OO-SDK-STUB-006",
                      "stub descriptor plugin_version is required",
                      base + ".plugin_version",
                      "Copy plugin version from the exported plugin spec.");
        }
        if (descriptor.entrypoint.empty()) {
            add_error(result,
                      "OO-SDK-STUB-007",
                      "stub descriptor entrypoint is required",
                      base + ".entrypoint",
                      "Declare the generated class, factory, or executable token.");
        }
        if (descriptor.body_json.empty()) {
            add_error(result,
                      "OO-SDK-STUB-008",
                      "stub descriptor body_json is required",
                      base + ".body_json",
                      "Generate ordered JSON metadata for editor and SDK audit.");
        } else {
            const auto parsed = OrderedJson::parse(descriptor.body_json, nullptr, false);
            if (parsed.is_discarded() || !parsed.is_object()) {
                add_error(result,
                          "OO-SDK-STUB-009",
                          "stub descriptor body_json must be a JSON object",
                          base + ".body_json",
                          "Serialize stub metadata as a JSON object.");
            }
        }
        if (descriptor.target == PluginStubTarget::kPythonPydantic) {
            if (descriptor.schema_id.empty() || descriptor.schema_version.empty()) {
                add_error(result,
                          "OO-SDK-STUB-010",
                          "python payload stub requires schema_id and schema_version",
                          base + ".schema_id",
                          "Bind generated Pydantic classes to a payload schema contract.");
            }
            if (descriptor.field_order.empty()) {
                add_error(result,
                          "OO-SDK-STUB-011",
                          "python payload stub requires ordered field metadata",
                          base + ".field_order",
                          "Keep editor display order stable in generated stubs.");
            }
        }
        if ((descriptor.target == PluginStubTarget::kCommandExecutable ||
             descriptor.target == PluginStubTarget::kProcessWorker) &&
            descriptor.manifest_node_id.empty()) {
            add_error(result,
                      "OO-SDK-STUB-012",
                      "process executable stub requires manifest_node_id",
                      base + ".manifest_node_id",
                      "Bind the executable contract to the node it implements.");
        }
        if (descriptor.requires_shared_artifacts &&
            descriptor.target != PluginStubTarget::kProcessWorker) {
            add_error(result,
                      "OO-SDK-STUB-013",
                      "shared artifact capability requires a process worker stub",
                      base + ".requires_shared_artifacts",
                      "Use executor_kind(process_worker) for framework-owned shared artifacts.");
        }
    }
    return result;
}

contracts::ContractValidationResult validate_sdk_log_options(
    const SdkLogOptions& options) {
    contracts::ContractValidationResult result;
    if (options.minimum_level == SdkLogLevel::kUnknown) {
        add_error(result,
                  "OO-SDK-LOG-001",
                  "SDK developer log level is unknown",
                  "sdk_log.minimum_level",
                  "Use trace, debug, info, warning, or error.");
    }
    if (options.max_bytes_per_run == 0U ||
        options.max_bytes_per_run > kMaxSdkLogBytesPerRun) {
        add_error(result,
                  "OO-SDK-LOG-002",
                  "SDK developer log byte budget is outside the allowed range",
                  "sdk_log.max_bytes_per_run",
                  "Use a value between 1 byte and 16 MiB per run.");
    }
    if (unsafe_relative_path(options.relative_log_path) ||
        !path_is_under_logs(options.relative_log_path)) {
        add_error(result,
                  "OO-SDK-LOG-003",
                  "SDK developer log path must be a safe relative path under logs/",
                  "sdk_log.relative_log_path",
                  "Use a package-local path such as logs/openocean_sdk.log.");
    }
    if (options.attributes.size() > 32U) {
        add_error(result,
                  "OO-SDK-LOG-004",
                  "SDK developer log attributes exceed the v1 limit",
                  "sdk_log.attributes",
                  "Keep SDK log attributes small and declarative.");
    }
    std::size_t index = 0;
    for (const auto& [key, value] : options.attributes) {
        const auto base = "sdk_log.attributes[" + std::to_string(index) + "]";
        if (key.empty() || key.size() > 64U || contains_nul(key)) {
            add_error(result,
                      "OO-SDK-LOG-005",
                      "SDK developer log attribute key is invalid",
                      base + ".key",
                      "Use short UTF-8 keys without NUL bytes.");
        }
        if (value.size() > 256U || contains_nul(value)) {
            add_error(result,
                      "OO-SDK-LOG-006",
                      "SDK developer log attribute value is invalid",
                      base + ".value",
                      "Use short UTF-8 values without NUL bytes.");
        }
        ++index;
    }
    return result;
}

contracts::ContractValidationResult validate_generated_files(
    const std::vector<GeneratedFile>& files) {
    contracts::ContractValidationResult result;
    if (files.empty()) {
        add_error(result,
                  "OO-SDK-FILE-001",
                  "SDK generated file set must not be empty",
                  "files",
                  "Generate manifest, schema, stubs, and package metadata before packaging.");
        return result;
    }

    std::set<std::string> paths;
    for (std::size_t index = 0; index < files.size(); ++index) {
        const auto& file = files[index];
        const auto base = "files[" + std::to_string(index) + "]";
        const auto path = rel_string(file.relative_path);
        if (file.kind == GeneratedFileKind::kUnknown) {
            add_error(result,
                      "OO-SDK-FILE-002",
                      "generated file kind is unknown",
                      base + ".kind",
                      "Use a declared SDK generated file kind.");
        }
        if (unsafe_relative_path(file.relative_path)) {
            add_error(result,
                      "OO-SDK-FILE-003",
                      "generated file path is unsafe: " + path,
                      base + ".relative_path",
                      "Use a non-empty relative path without absolute roots or parent-directory traversal.");
        } else if (!paths.insert(path).second) {
            add_error(result,
                      "OO-SDK-FILE-004",
                      "duplicate generated file path: " + path,
                      base + ".relative_path",
                      "Every generated file path must be unique.");
        }
        if (file.kind != GeneratedFileKind::kRuntimeBinary &&
            file.kind != GeneratedFileKind::kBundledPackage &&
            contains_nul(file.content)) {
            add_error(result,
                      "OO-SDK-FILE-005",
                      "generated file content contains NUL bytes",
                      base + ".content",
                      "Only runtime binaries and validated bundled APKG files may be binary.");
        }
    }
    return result;
}

PluginStubDescriptor build_cpp_sdk_stub_descriptor(const EditorPluginSpec& spec) {
    OrderedJson body;
    body["target"] = owned(to_string(PluginStubTarget::kCppSdk));
    body["include"] = "openocean/plugin/sdk.hpp";
    body["builder"] = "openocean::plugin::PluginSdkBuilder";
    body["plugin_id"] = spec.plugin_id;
    body["plugin_version"] = spec.version;
    body["payload_count"] = spec.payloads.size();
    body["node_count"] = spec.nodes.size();
    body["payloads"] = OrderedJson::array();
    for (const auto& payload : spec.payloads) {
        OrderedJson item;
        item["schema_id"] = payload.schema_id;
        item["schema_version"] = payload.schema_version;
        body["payloads"].push_back(std::move(item));
    }
    body["nodes"] = OrderedJson::array();
    for (const auto& node : spec.nodes) {
        body["nodes"].push_back(node_json(node));
    }

    PluginStubDescriptor descriptor;
    descriptor.target = PluginStubTarget::kCppSdk;
    descriptor.name = spec.plugin_id + ".cpp_sdk";
    descriptor.plugin_id = spec.plugin_id;
    descriptor.plugin_version = spec.version;
    if (!spec.nodes.empty()) descriptor.manifest_node_id = spec.nodes.front().id;
    descriptor.entrypoint = "openocean::plugin::PluginSdkBuilder";
    descriptor.transport = "in_process";
    descriptor.protocol = "openocean.plugin.sdk.v1";
    descriptor.body_json = body.dump();
    return descriptor;
}

PluginStubDescriptor build_python_pydantic_stub_descriptor(
    const EditorPluginSpec& plugin,
    const EditorPayloadSpec& payload,
    std::string class_name) {
    const auto fields = stable_fields(payload);
    OrderedJson body;
    body["target"] = owned(to_string(PluginStubTarget::kPythonPydantic));
    body["class_name"] = class_name;
    body["plugin_id"] = plugin.plugin_id;
    body["plugin_version"] = plugin.version;
    body["schema_id"] = payload.schema_id;
    body["schema_version"] = payload.schema_version;
    body["fields"] = OrderedJson::array();
    body["class_source"] = pydantic_class_source(payload, class_name);

    std::vector<std::string> order;
    order.reserve(fields.size());
    for (const auto& field : fields) {
        order.push_back(field.id);
        body["fields"].push_back(field_json(field));
    }

    PluginStubDescriptor descriptor;
    descriptor.target = PluginStubTarget::kPythonPydantic;
    descriptor.name = plugin.plugin_id + "." + payload.schema_id + ".pydantic";
    descriptor.plugin_id = plugin.plugin_id;
    descriptor.plugin_version = plugin.version;
    if (!plugin.nodes.empty()) descriptor.manifest_node_id = plugin.nodes.front().id;
    descriptor.schema_id = payload.schema_id;
    descriptor.schema_version = payload.schema_version;
    descriptor.entrypoint = std::move(class_name);
    descriptor.transport = "in_process";
    descriptor.protocol = "pydantic.v2";
    descriptor.body_json = body.dump();
    descriptor.field_order = std::move(order);
    return descriptor;
}

PluginStubDescriptor build_command_executable_stub_descriptor(
    const EditorPluginSpec& plugin,
    const EditorNodeSpec& node,
    std::string executable_token) {
    OrderedJson body;
    body["target"] = owned(to_string(PluginStubTarget::kCommandExecutable));
    body["plugin_id"] = plugin.plugin_id;
    body["plugin_version"] = plugin.version;
    body["manifest_node_id"] = node.id;
    body["protocol"] = "openocean.command_runtime.v1";
    body["executable"] = executable_token;
    body["arguments"] = OrderedJson::array({"--input", "{input}", "--output", "{output}"});
    body["staging"] = OrderedJson{{"input_file", "input.json"},
                                  {"output_file", "output.json"},
                                  {"require_json_input", true},
                                  {"require_json_output", true}};
    body["node"] = node_json(node);
    body["cache_identity_hint"] = plugin.plugin_id + ":" + node.id + ":" + plugin.version;

    PluginStubDescriptor descriptor;
    descriptor.target = PluginStubTarget::kCommandExecutable;
    descriptor.name = plugin.plugin_id + "." + node.id + ".command";
    descriptor.plugin_id = plugin.plugin_id;
    descriptor.plugin_version = plugin.version;
    descriptor.manifest_node_id = node.id;
    if (!node.input_schema_ids.empty()) descriptor.schema_id = node.input_schema_ids.front();
    descriptor.entrypoint = std::move(executable_token);
    descriptor.transport = "process";
    descriptor.protocol = "openocean.command_runtime.v1";
    descriptor.body_json = body.dump();
    return descriptor;
}

PluginStubDescriptor build_process_worker_stub_descriptor(
    const EditorPluginSpec& plugin,
    const EditorNodeSpec& node,
    std::string executable_token,
    bool shared_artifacts) {
    constexpr auto protocol = "openocean.process_worker.v3";
    OrderedJson body;
    body["target"] = owned(to_string(PluginStubTarget::kProcessWorker));
    body["plugin_id"] = plugin.plugin_id;
    body["plugin_version"] = plugin.version;
    body["manifest_node_id"] = node.id;
    body["protocol"] = protocol;
    body["executable"] = executable_token;
    body["arguments"] = OrderedJson::array();
    body["node"] = node_json(node);
    body["pool"] = OrderedJson{{"required", true},
                               {"worker_concurrency", "process_per_request_lane"}};
    body["capabilities"] = OrderedJson{
        {"shared_artifacts", shared_artifacts},
        {"shared_artifact_layouts", shared_artifacts
            ? OrderedJson::array({"openocean.shared.v2"})
            : OrderedJson::array()},
        {"artifact_transports", shared_artifacts
            ? OrderedJson::array({"shared_memory", "file"})
            : OrderedJson::array({"file"})},
    };
    body["cache_identity_hint"] = plugin.plugin_id + ":" + node.id + ":" +
                                  plugin.version + ":" + protocol;

    PluginStubDescriptor descriptor;
    descriptor.target = PluginStubTarget::kProcessWorker;
    descriptor.name = plugin.plugin_id + "." + node.id + ".process_worker";
    descriptor.plugin_id = plugin.plugin_id;
    descriptor.plugin_version = plugin.version;
    descriptor.manifest_node_id = node.id;
    if (!node.input_schema_ids.empty()) descriptor.schema_id = node.input_schema_ids.front();
    descriptor.entrypoint = std::move(executable_token);
    descriptor.transport = "process_pool";
    descriptor.protocol = protocol;
    descriptor.body_json = body.dump();
    descriptor.requires_shared_artifacts = shared_artifacts;
    return descriptor;
}

[[nodiscard]] OrderedJson sample_pin(std::string id,
                                     std::string display_name,
                                     std::string direction,
                                     std::string schema_id) {
    OrderedJson pin;
    pin["id"] = std::move(id);
    pin["display_name"] = std::move(display_name);
    pin["direction"] = std::move(direction);
    pin["kind"] = "data";
    pin["contract_version"] = 1;
    pin["type_id"] = schema_id + ".payload";
    pin["schema_id"] = std::move(schema_id);
    return pin;
}

[[nodiscard]] OrderedJson sample_graph_for(const EditorPluginSpec& plugin,
                                           const EditorNodeSpec& node) {
    OrderedJson graph;
    graph["id"] = plugin.plugin_id + ".sdk.sample";
    graph["metadata"] = OrderedJson{
        {"name", plugin.name + " SDK sample"},
        {"version", 1},
        {"description", "Minimal SDK-generated sample graph for runtime feasibility checks."},
        {"ui", OrderedJson::object()},
    };

    OrderedJson graph_node;
    graph_node["id"] = "sample_node";
    graph_node["manifest_node_id"] = node.id;
    graph_node["display_name"] = node.display_name.empty() ? node.id : node.display_name;
    graph_node["plugin_id"] = plugin.plugin_id;
    graph_node["plugin_version"] = plugin.version;
    graph_node["abi_version"] = plugin.abi_version;
    graph_node["contract_version"] = 1;
    graph_node["input_mode"] = node.input_modes.empty()
        ? "memory"
        : owned(to_string(node.input_modes.front()));
    graph_node["streaming_mode"] = node.streaming_modes.empty()
        ? "none"
        : owned(to_string(node.streaming_modes.front()));
    graph_node["metadata"] = OrderedJson{
        {"position_x", 0.0},
        {"position_y", 0.0},
        {"comment", "SDK-generated smoke node. Runtime host patches installed-worker cache identity."},
        {"ui", OrderedJson::object()},
    };
    graph_node["inputs"] = OrderedJson::array();
    if (!node.input_schema_ids.empty()) {
        graph_node["inputs"].push_back(sample_pin("input",
                                                  "Input",
                                                  "input",
                                                  node.input_schema_ids.front()));
    }
    graph_node["outputs"] = OrderedJson::array();
    if (!node.output_schema_ids.empty()) {
        graph_node["outputs"].push_back(sample_pin("output",
                                                   "Output",
                                                   "output",
                                                   node.output_schema_ids.front()));
    }

    graph["nodes"] = OrderedJson::array({std::move(graph_node)});
    graph["edges"] = OrderedJson::array();
    graph["subgraphs"] = OrderedJson::array();
    return graph;
}

void set_sample_field(OrderedJson& root,
                      std::string_view field_path,
                      OrderedJson value) {
    auto* current = &root;
    std::size_t offset = 0;
    while (offset < field_path.size()) {
        const auto separator = field_path.find('.', offset);
        const auto terminal = separator == std::string_view::npos;
        const auto segment = field_path.substr(
            offset,
            terminal ? field_path.size() - offset : separator - offset);
        if (terminal) {
            (*current)[std::string(segment)] = std::move(value);
            return;
        }
        auto& child = (*current)[std::string(segment)];
        if (!child.is_object()) child = OrderedJson::object();
        current = &child;
        offset = separator + 1U;
    }
}

[[nodiscard]] OrderedJson sample_payload_for(const EditorPayloadSpec& payload) {
    OrderedJson sample = OrderedJson::object();
    for (const auto& field : stable_fields(payload)) {
        OrderedJson value;
        if (!field.default_value.empty()) {
            const auto parsed = OrderedJson::parse(field.default_value,
                                                   nullptr,
                                                   false);
            if (parsed.is_discarded()) {
                value = field.default_value;
            } else {
                value = parsed;
            }
        } else {
            switch (field.type) {
            case contracts::PayloadValueType::kString:
            case contracts::PayloadValueType::kArtifactRef:
                value = "";
                break;
            case contracts::PayloadValueType::kFloat64:
            case contracts::PayloadValueType::kInt64:
                value = 0;
                break;
            case contracts::PayloadValueType::kBool:
                value = false;
                break;
            case contracts::PayloadValueType::kJson:
                value = OrderedJson::object();
                break;
            case contracts::PayloadValueType::kArrayFloat64:
            case contracts::PayloadValueType::kTensorFloat64:
                value = OrderedJson::array();
                break;
            case contracts::PayloadValueType::kUnknown:
                value = nullptr;
                break;
            }
        }
        set_sample_field(sample, field.id, std::move(value));
    }
    return sample;
}

InterfaceBindBuilder interface_bind(std::string plugin_id,
                                    std::string name,
                                    std::string version) {
    return InterfaceBindBuilder(std::move(plugin_id),
                                std::move(name),
                                std::move(version));
}

PluginSdkPackage build_sdk_package_from_spec(
    const EditorPluginSpec& spec,
    SdkExecutorKind executor_kind,
    const std::string& command_entrypoint,
    bool shared_artifacts,
    SdkLogOptions sdk_log) {
    PluginSdkPackage package;
    package.spec = spec;
    package.sdk_log = std::move(sdk_log);
    package.export_result = export_editor_plugin(package.spec);
    package.stubs.validation = package.export_result.validation;
    package.stubs.validation.merge(validate_sdk_log_options(package.sdk_log));

    if (executor_kind == SdkExecutorKind::kUnknown) {
        add_error(package.stubs.validation,
                  "OO-SDK-BIND-001",
                  "interface_bind executor kind is unknown",
                  "executor_kind",
                  "Use in_process_cpp, python_pydantic, or command_executable.");
    }
    if ((executor_kind == SdkExecutorKind::kCommandExecutable ||
         executor_kind == SdkExecutorKind::kProcessWorker) &&
        command_entrypoint.empty()) {
        add_error(package.stubs.validation,
                  "OO-SDK-BIND-002",
                  "process executor entrypoint is required",
                  "command_entrypoint",
                  "Declare the executable token used by generated process stubs.");
    }
    if (shared_artifacts && executor_kind != SdkExecutorKind::kProcessWorker) {
        add_error(package.stubs.validation,
                  "OO-SDK-BIND-003",
                  "shared artifact capability requires process_worker executor kind",
                  "shared_artifacts",
                  "Set executor_kind(process_worker) before enabling shared artifacts.");
    }

    if (!package.export_result.ok()) {
        return package;
    }

    package.stubs.descriptors.push_back(build_cpp_sdk_stub_descriptor(package.spec));
    for (const auto& payload : package.spec.payloads) {
        auto class_name = safe_token(payload.schema_id);
        if (class_name.empty() ||
            !((class_name.front() >= 'a' && class_name.front() <= 'z') ||
              (class_name.front() >= 'A' && class_name.front() <= 'Z') ||
              class_name.front() == '_')) {
            class_name.insert(0, "Payload_");
        }
        class_name += "_Model";
        package.stubs.descriptors.push_back(
            build_python_pydantic_stub_descriptor(package.spec,
                                                  payload,
                                                  std::move(class_name)));
    }
    for (const auto& node : package.spec.nodes) {
        if (executor_kind == SdkExecutorKind::kBlueprintProgram) {
            continue;
        }
        if (executor_kind == SdkExecutorKind::kProcessWorker) {
            package.stubs.descriptors.push_back(
                build_process_worker_stub_descriptor(package.spec,
                                                     node,
                                                     command_entrypoint,
                                                     shared_artifacts));
        } else {
            package.stubs.descriptors.push_back(
                build_command_executable_stub_descriptor(package.spec,
                                                         node,
                                                         command_entrypoint));
        }
    }
    package.stubs.validation.merge(validate_stub_package(package.stubs));
    return package;
}

std::vector<GeneratedFile> generate_sdk_files(const PluginSdkPackage& package,
                                              const ApkgBuildOptions& options) {
    std::vector<GeneratedFile> files;
    if (!package.ok()) return files;

    files.push_back(GeneratedFile{GeneratedFileKind::kManifestJson,
                                  "manifest.json",
                                  package.manifest().to_json()});

    for (const auto& payload : package.export_result.payloads) {
        const auto schema_name = safe_token(payload.schema.schema_id);
        files.push_back(GeneratedFile{GeneratedFileKind::kSchemaJson,
                                      std::filesystem::path("schemas") /
                                          (schema_name + ".json"),
                                      payload.schema.to_json()});
        files.push_back(GeneratedFile{GeneratedFileKind::kInterfaceJson,
                                      interface_file_path(payload.schema),
                                      interface_metadata_json(payload.schema).dump()});
        files.push_back(GeneratedFile{GeneratedFileKind::kEditorJson,
                                      std::filesystem::path("editor") /
                                          "payloads" / (schema_name + ".json"),
                                      payload.editor_json});
        const auto editor_json = nlohmann::json::parse(payload.editor_json, nullptr, false);
        if (!editor_json.is_discarded()) {
            auto editor_yaml = io::json_to_yaml(editor_json);
            if (editor_yaml.ok()) {
                files.push_back(GeneratedFile{GeneratedFileKind::kEditorYaml,
                                              std::filesystem::path("editor") /
                                                  "payloads" / (schema_name + ".yaml"),
                                              std::move(editor_yaml).value()});
            }
        }
    }

    // The declared package entrypoint is independent of the source file name.
    auto runtime_destination = [&](const std::filesystem::path& executable) {
        if (!package.package_spec_json.empty()) {
            const auto spec = OrderedJson::parse(package.package_spec_json, nullptr, false);
            if (spec.is_object() && spec.contains("execution") &&
                spec["execution"].is_object()) {
                const auto entrypoint = spec["execution"].value("entrypoint", std::string{});
                const auto destination = io::path_from_utf8(entrypoint);
                if (!entrypoint.empty() && !unsafe_relative_path(destination)) return destination;
            }
        }
        return std::filesystem::path("runtime") / executable.filename();
    };

    auto explicitly_supplied = [&](const std::filesystem::path& executable) {
        const auto destination = runtime_destination(executable);
        return std::any_of(options.additional_files.begin(), options.additional_files.end(),
            [&](const GeneratedFile& file) { return file.relative_path == destination; });
    };

    auto packaged_stub = [&](const PluginStubDescriptor& descriptor) {
        auto body = OrderedJson::parse(descriptor.body_json, nullptr, false);
        const auto executable = io::path_from_utf8(descriptor.entrypoint);
        std::error_code ec;
        if (body.is_object() && (explicitly_supplied(executable) ||
            (std::filesystem::is_regular_file(executable, ec) && !ec))) {
            body["executable"] = rel_string(runtime_destination(executable));
        }
        return body.is_object() ? body.dump() : descriptor.body_json;
    };

    for (const auto& descriptor : package.stubs.descriptors) {
        const auto relative_path = generated_stub_relative_path(descriptor);
        if (descriptor.target == PluginStubTarget::kCppSdk) {
            std::string source;
            source += "#pragma once\n";
            source += "#include <openocean/plugin/sdk.hpp>\n\n";
            source += "namespace openocean::generated_plugin {\n";
            source += "inline constexpr const char* kPluginId = \"" +
                      descriptor.plugin_id + "\";\n";
            source += "inline constexpr const char* kPluginVersion = \"" +
                      descriptor.plugin_version + "\";\n";
            source += "}  // namespace openocean::generated_plugin\n";
            files.push_back(GeneratedFile{GeneratedFileKind::kCppStub,
                                          relative_path,
                                          std::move(source)});
        } else if (descriptor.target == PluginStubTarget::kPythonPydantic) {
            const auto body = OrderedJson::parse(descriptor.body_json,
                                                nullptr,
                                                false);
            std::string source;
            if (body.is_object() && body.contains("class_source") &&
                body["class_source"].is_string()) {
                source = body["class_source"].get<std::string>();
            } else {
                source = "# invalid pydantic descriptor\n";
            }
            files.push_back(GeneratedFile{GeneratedFileKind::kPythonStub,
                                          relative_path,
                                          std::move(source)});
        } else if (descriptor.target == PluginStubTarget::kCommandExecutable) {
            files.push_back(GeneratedFile{GeneratedFileKind::kCommandStub,
                                          relative_path,
                                          packaged_stub(descriptor)});
            const auto executable = io::path_from_utf8(descriptor.entrypoint);
            std::error_code ec;
            if (!executable.empty() && !explicitly_supplied(executable) && std::filesystem::is_regular_file(executable, ec) &&
                !ec && !unsafe_relative_path(executable.filename())) {
                files.push_back(GeneratedFile{
                    GeneratedFileKind::kRuntimeBinary,
                    runtime_destination(executable),
                    read_binary_file_content(executable)});
            }
        } else if (descriptor.target == PluginStubTarget::kProcessWorker) {
            files.push_back(GeneratedFile{GeneratedFileKind::kProcessWorkerStub,
                                          relative_path,
                                          packaged_stub(descriptor)});
            const auto executable = io::path_from_utf8(descriptor.entrypoint);
            std::error_code ec;
            if (!executable.empty() && !explicitly_supplied(executable) &&
                std::filesystem::is_regular_file(executable, ec) &&
                !ec &&
                !unsafe_relative_path(executable.filename())) {
                files.push_back(GeneratedFile{
                    GeneratedFileKind::kRuntimeBinary,
                    runtime_destination(executable),
                    read_binary_file_content(executable)});
            }
        }
    }

    if (!package.license_text.empty()) {
        files.push_back(GeneratedFile{GeneratedFileKind::kLicense,
                                      "LICENSE.txt",
                                      package.license_text});
    }

    if (!package.package_spec_json.empty()) {
        files.push_back(GeneratedFile{GeneratedFileKind::kPackageSpec,
                                      "package-spec.json",
                                      package.package_spec_json});
    }

    if (options.include_samples && !package.spec.nodes.empty()) {
        const auto& node = package.spec.nodes.front();
        auto graph = sample_graph_for(package.spec, node);
        files.push_back(GeneratedFile{GeneratedFileKind::kSampleGraph,
                                      std::filesystem::path("samples") /
                                          "graph.json",
                                      graph.dump()});
    }

    if (options.include_samples && !package.spec.payloads.empty()) {
        const auto& payload = package.spec.payloads.front();
        auto sample = sample_payload_for(payload);
        files.push_back(GeneratedFile{GeneratedFileKind::kSamplePayload,
                                      std::filesystem::path("samples") /
                                          "input.json",
                                      sample.dump()});
        files.push_back(GeneratedFile{GeneratedFileKind::kSamplePayload,
                                      std::filesystem::path("samples") /
                                          "test_payload.json",
                                      sample.dump()});
    }

    if (package.sdk_log.enabled) {
        files.push_back(GeneratedFile{GeneratedFileKind::kDeveloperLog,
                                      std::filesystem::path("logs") / "README.md",
                                      sdk_log_readme(package)});
        files.push_back(GeneratedFile{GeneratedFileKind::kDeveloperLog,
                                      std::filesystem::path("logs") /
                                          "openocean_sdk.log.example",
                                      sdk_log_example(package)});
    }

    if (package.certification_fault_fixture.has_value()) {
        files.push_back(GeneratedFile{
            GeneratedFileKind::kManifestJson,
            std::filesystem::path(kCertificationFaultFixturePath),
            certification_fault_fixture_to_json(
                *package.certification_fault_fixture).dump(),
        });
    }

    files.insert(files.end(), options.additional_files.begin(),
                 options.additional_files.end());

    return files;
}

Result<ApkgPackage> build_apkg_package(const PluginSdkPackage& package,
                                       const std::filesystem::path& package_root,
                                       const ApkgBuildOptions& options) {
    if (!package.ok()) {
        return Result<ApkgPackage>::Error(validation_status(
            package.export_result.validation.ok() ? package.stubs.validation
                                                  : package.export_result.validation,
            "cannot build .apkg from invalid SDK package"));
    }
    if (package.certification_fault_fixture.has_value()) {
        const auto fixture_validation = validate_certification_fault_fixture(
            *package.certification_fault_fixture);
        if (!fixture_validation.ok()) {
            return Result<ApkgPackage>::Error(validation_status(
                fixture_validation,
                "cannot build .apkg with an invalid certification fault fixture",
                "certification_fault_fixture"));
        }
    }
    if (package_root.empty() || package_root.extension() != ".apkg") {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument,
            "SDK package root must use .apkg directory extension",
            "package_root",
            "Use a directory path such as openocean.example-1.0.0.apkg."));
    }

    std::error_code ec;
    if (std::filesystem::exists(package_root, ec) && !ec) {
        if (!std::filesystem::is_directory(package_root, ec) || ec) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kInvalidArgument,
                "SDK package root exists and is not a directory",
                "package_root",
                "Choose a fresh .apkg directory path."));
        }
        if (std::filesystem::directory_iterator(package_root, ec) !=
            std::filesystem::directory_iterator()) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kInvalidArgument,
                "SDK package root already contains files",
                "package_root",
                "Build into a fresh .apkg directory."));
        }
    }

    auto files = generate_sdk_files(package, options);
    OrderedJson metadata;
    metadata["format"] = "openocean.apkg.directory.v1";
    metadata["package_name"] = options.package_name.empty()
                                   ? package.spec.plugin_id + "-" + package.spec.version
                                   : options.package_name;
    metadata["plugin_id"] = package.spec.plugin_id;
    metadata["plugin_version"] = package.spec.version;
    metadata["abi_version"] = package.spec.abi_version;
    metadata["sdk"] = "openocean.sdk.toolchain.v1";
    metadata["stable_abi_version"] = std::string(wire::kStableAbiVersion);
    metadata["payload_encoding"] = std::string(wire::kStablePayloadEncoding);
    metadata["sdk_log"] = sdk_log_options_json(package.sdk_log);
    metadata["interfaces"] = OrderedJson::array();
    for (const auto& payload : package.export_result.payloads) {
        metadata["interfaces"].push_back(interface_package_entry(payload.schema));
    }
    metadata["capabilities"] = OrderedJson{
        {"process_worker", false},
        {"shared_artifacts", false},
    };
    metadata["certification"] = OrderedJson::object();
    if (package.certification_fault_fixture.has_value()) {
        metadata["certification"] = OrderedJson{
            {"fault_fixture_path", owned(kCertificationFaultFixturePath)},
            {"fault_fixture_format", package.certification_fault_fixture->format},
            {"fault_fixture_version",
             package.certification_fault_fixture->format_version},
        };
    }
    metadata["files"] = OrderedJson::array();
    for (const auto& file : files) {
        metadata["files"].push_back(OrderedJson{
            {"path", rel_string(file.relative_path)},
            {"kind", owned(to_string(file.kind))},
        });
    }
    for (const auto& descriptor : package.stubs.descriptors) {
        if (descriptor.target == PluginStubTarget::kProcessWorker) {
            metadata["capabilities"]["process_worker"] = true;
        }
        if (descriptor.requires_shared_artifacts) {
            metadata["capabilities"]["shared_artifacts"] = true;
        }
    }
    files.insert(files.begin(),
                 GeneratedFile{GeneratedFileKind::kPackageMetadata,
                               "package.json",
                               metadata.dump()});

    auto validation = validate_generated_files(files);
    if (!validation.ok()) {
        return Result<ApkgPackage>::Error(validation_status(
            validation,
            "SDK generated files failed validation"));
    }

    std::filesystem::create_directories(package_root, ec);
    if (ec) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kIoError,
            "failed to create .apkg package root",
            "package_root",
            "Choose a writable package directory."));
    }

    std::map<std::string, std::string> digests;
    for (const auto& file : files) {
        const auto path = rel_string(file.relative_path);
        digests[path] = digest_text(file.content);
        auto status = write_generated_file(package_root, file);
        if (!status.ok()) return Result<ApkgPackage>::Error(std::move(status));
    }

    const auto package_hash = package_digest(digests);
    OrderedJson digest_json;
    digest_json["format"] = "openocean.apkg.digests.v1";
    digest_json["package_digest"] = package_hash;
    digest_json["files"] = OrderedJson::object();
    for (const auto& [path, digest] : digests) {
        digest_json["files"][path] = digest;
    }
    const auto digest_content = digest_json.dump();
    auto status = write_text_file(package_root / "digests.json",
                                  digest_content);
    if (!status.ok()) return Result<ApkgPackage>::Error(std::move(status));
    files.push_back(GeneratedFile{GeneratedFileKind::kDigestJson,
                                  "digests.json",
                                  digest_content});

    ApkgPackage built;
    built.package_root = package_root;
    built.manifest = package.manifest();
    built.files = std::move(files);
    built.file_digests = std::move(digests);
    built.package_digest = package_hash;
    built.validation = {};
    return Result<ApkgPackage>::Ok(std::move(built));
}

Result<ApkgPackage> pack_apkg_archive(
    const std::filesystem::path& package_root,
    const std::filesystem::path& archive_path) {
    if (archive_path.empty() || archive_path.extension() != ".apkg") {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument,
            "compressed APKG path must use the .apkg extension",
            "archive_path",
            "Choose a fresh file path ending in .apkg."));
    }
    auto inspected = inspect_apkg_package(package_root);
    if (inspected.is_error()) return inspected;
    std::error_code ec;
    if (std::filesystem::exists(archive_path, ec)) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument,
            "compressed APKG output already exists",
            "archive_path",
            "Choose a fresh output file."));
    }
    std::filesystem::create_directories(archive_path.parent_path(), ec);
    if (ec) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kIoError, "failed to create APKG output directory",
            "archive_path", "Choose a writable output directory."));
    }

    archive* writer = archive_write_new();
    if (writer == nullptr) {
        return Result<ApkgPackage>::Error(archive_status(
            "failed to allocate APKG archive writer", nullptr));
    }
    archive_write_set_format_zip(writer);
    archive_write_set_options(writer, "zip:compression=deflate");
#ifdef _WIN32
    const auto archive_open_result =
        archive_write_open_filename_w(writer, archive_path.c_str());
#else
    const auto archive_open_result =
        archive_write_open_filename(writer, archive_path.c_str());
#endif
    if (archive_open_result != ARCHIVE_OK) {
        auto status = archive_status("failed to open compressed APKG output", writer);
        archive_write_free(writer);
        return Result<ApkgPackage>::Error(std::move(status));
    }

    auto package = std::move(inspected).value();
    for (const auto& file : package.files) {
        if (unsafe_relative_path(file.relative_path)) {
            archive_write_close(writer);
            archive_write_free(writer);
            std::filesystem::remove(archive_path, ec);
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kInvalidArgument, "APKG contains an unsafe archive path",
                rel_string(file.relative_path), "Only package safe relative files."));
        }
        archive_entry* entry = archive_entry_new();
        const auto relative = rel_string(file.relative_path);
        archive_entry_set_pathname_utf8(entry, relative.c_str());
        archive_entry_set_filetype(entry, AE_IFREG);
        archive_entry_set_perm(entry, file.kind == GeneratedFileKind::kRuntimeBinary ? 0755 : 0644);
        archive_entry_set_size(entry, static_cast<la_int64_t>(file.content.size()));
        const bool header_ok = archive_write_header(writer, entry) == ARCHIVE_OK;
        const auto written = header_ok && !file.content.empty()
                                 ? archive_write_data(writer, file.content.data(), file.content.size())
                                 : static_cast<la_ssize_t>(file.content.size());
        archive_entry_free(entry);
        if (!header_ok || written != static_cast<la_ssize_t>(file.content.size())) {
            auto status = archive_status("failed to write compressed APKG entry", writer,
                                         relative);
            archive_write_close(writer);
            archive_write_free(writer);
            std::filesystem::remove(archive_path, ec);
            return Result<ApkgPackage>::Error(std::move(status));
        }
    }
    if (archive_write_close(writer) != ARCHIVE_OK) {
        auto status = archive_status("failed to finalize compressed APKG", writer);
        archive_write_free(writer);
        std::filesystem::remove(archive_path, ec);
        return Result<ApkgPackage>::Error(std::move(status));
    }
    archive_write_free(writer);
    package.package_root = archive_path;
    return Result<ApkgPackage>::Ok(std::move(package));
}

Result<ApkgPackage> build_composite_apkg_archive(
    const PluginPackageSpec& spec,
    const std::filesystem::path& archive_path,
    const CompositeApkgBuildOptions& options) {
    const auto validation = validate_plugin_package_spec(spec);
    if (!validation.ok()) {
        return Result<ApkgPackage>::Error(validation_status(
            validation, "cannot build composite APKG from invalid package spec"));
    }
    if (spec.execution.kind != PackageExecutionKind::kBlueprintProgram ||
        !spec.execution.composite.has_value()) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument,
            "composite APKG build requires blueprint_program execution",
            "execution.kind",
            "Declare a PackageSpec v2 composite program."));
    }
    if (options.authoring_root.empty()) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument, "composite authoring root is required",
            "authoring_root", "Pass the project or export root containing the root asset."));
    }

    std::error_code ec;
    const auto authoring_root =
        std::filesystem::weakly_canonical(options.authoring_root, ec);
    if (ec || !std::filesystem::is_directory(authoring_root, ec) || ec) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument, "composite authoring root is invalid",
            "authoring_root", "Pass an existing local authoring directory."));
    }
    const auto& composite = *spec.execution.composite;
    ApkgBuildOptions build_options;
    build_options.include_samples = false;
    auto asset_specs = composite.assets;
    if (asset_specs.empty()) {
        asset_specs.push_back(CompositeAssetSpec{
            composite.root_asset_path, composite.root_asset_id, {},
            composite.content_digest, composite.execution_digest});
    }
    std::optional<project::BlueprintAsset> root_asset;
    for (std::size_t index = 0; index < asset_specs.size(); ++index) {
        const auto& declared = asset_specs[index];
        const auto field_path = "execution.composite.assets[" +
                                std::to_string(index) + "]";
        const auto asset_path = std::filesystem::weakly_canonical(
            authoring_root / declared.asset_path, ec);
        if (ec || !std::filesystem::is_regular_file(asset_path, ec) || ec ||
            !path_is_within(asset_path, authoring_root)) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kInvalidArgument,
                "composite Blueprint asset is missing or escapes the authoring root",
                field_path + ".asset_path",
                "Package every declared .oobp.json below the authoring root."));
        }
        auto asset_text = read_text_file(asset_path, field_path + ".asset_path");
        if (asset_text.is_error()) {
            return Result<ApkgPackage>::Error(asset_text.status());
        }
        auto asset = project::BlueprintAsset::from_json(asset_text.value());
        if (asset.is_error()) return Result<ApkgPackage>::Error(asset.status());
        auto execution_digest = asset.value().document.compute_execution_digest();
        if (execution_digest.is_error()) {
            return Result<ApkgPackage>::Error(execution_digest.status());
        }
        const auto expected_type = declared.asset_type.empty()
            ? asset.value().asset_type : declared.asset_type;
        if (asset.value().asset_id.value() != declared.asset_id ||
            asset.value().asset_type != expected_type ||
            asset.value().document.content_digest != declared.content_digest ||
            execution_digest.value() != declared.execution_digest) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kCacheCorrupt,
                "composite Blueprint asset facts do not match PackageSpec",
                field_path,
                "Refresh the composite PackageSpec from the current Blueprint assets."));
        }
        if (declared.asset_id == composite.root_asset_id) {
            root_asset = std::move(asset).value();
        }
        build_options.additional_files.push_back(GeneratedFile{
            GeneratedFileKind::kBlueprintAsset,
            declared.asset_path,
            asset_text.value(),
        });
    }

    if (!root_asset) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kMissingDependency, "composite root asset is not packaged",
            "execution.composite.root_asset_id", "Package the declared root Blueprint asset."));
    }
    for (std::size_t index = 0; index < composite.public_bindings.size(); ++index) {
        const auto& binding = composite.public_bindings[index];
        const auto path = "execution.composite.public_bindings[" + std::to_string(index) + "]";
        if (binding.internal_asset_id != composite.root_asset_id) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kMissingDependency, "public binding must target the root asset",
                path + ".internal_asset_id", "Expose nested interfaces through the root asset."));
        }
        const auto* pin = root_asset->document.graph.find_pin(
            binding.internal_node_id, binding.internal_pin_id);
        const auto expected_direction = binding.direction == CompositePortDirection::kInput
            ? blueprint::PinDirection::kOutput : blueprint::PinDirection::kInput;
        const auto expected_kind = binding.kind == CompositePortKind::kExec
            ? blueprint::PinKind::kExec : (binding.kind == CompositePortKind::kEvent
                ? blueprint::PinKind::kEvent : blueprint::PinKind::kData);
        if (pin == nullptr || pin->direction != expected_direction ||
            pin->kind != expected_kind || (expected_kind == blueprint::PinKind::kData &&
                (pin->schema_id != binding.schema_id || pin->type_id != binding.type_id))) {
            return Result<ApkgPackage>::Error(Status::Error(
                ErrorCode::kTypeMismatch, "public binding does not match the internal pin contract",
                "plugin.sdk", binding.internal_node_id, binding.internal_pin_id, path,
                "Map public inputs to internal outputs and public outputs to internal inputs; match kind, schema and type."));
        }
    }

    OrderedJson dependency_lock{
        {"format", "openocean.plugin_dependency_lock.v1"},
        {"dependencies", OrderedJson::array()},
    };
    for (const auto& dependency : composite.dependencies) {
        dependency_lock["dependencies"].push_back(dependency_json(dependency));
    }
    build_options.additional_files.push_back(GeneratedFile{
        GeneratedFileKind::kDependencyLock,
        "dependencies.lock.json",
        dependency_lock.dump(),
    });

    std::uint64_t bundled_bytes = 0;
    if (options.bundle_dependencies && !composite.dependencies.empty()) {
        if (options.dependency_store_root.empty()) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kInvalidArgument,
                "dependency store root is required when bundling dependencies",
                "dependency_store_root",
                "Pass the validated plugin store used to resolve exact dependency locks."));
        }
        const auto store_root =
            std::filesystem::weakly_canonical(options.dependency_store_root, ec);
        if (ec || !std::filesystem::is_directory(store_root, ec) || ec) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kInvalidArgument, "dependency store root is invalid",
                "dependency_store_root", "Pass an existing plugin store."));
        }
        auto registry_text = read_text_file(store_root / "registry.json", "registry.json");
        if (registry_text.is_error()) {
            return Result<ApkgPackage>::Error(registry_text.status());
        }
        const auto registry = OrderedJson::parse(registry_text.value(), nullptr, false);
        if (!registry.is_object() || !registry.contains("packages") ||
            !registry["packages"].is_array()) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kCacheCorrupt, "dependency store registry is malformed",
                "registry.json", "Rebuild the plugin registry before bundling."));
        }

        const auto dependency_identity = [](std::string_view plugin_id,
                                            std::string_view version) {
            return std::string(plugin_id) + "@" + std::string(version);
        };
        const auto root_dependency_key =
            dependency_identity(spec.plugin.spec.plugin_id, spec.plugin.spec.version);
        std::vector<std::pair<PluginDependencySpec, std::size_t>> pending;
        pending.reserve(composite.dependencies.size());
        std::transform(composite.dependencies.begin(), composite.dependencies.end(),
            std::back_inserter(pending), [](const PluginDependencySpec& dependency) {
                return std::pair<PluginDependencySpec, std::size_t>{dependency, 1U};
            });
        std::map<std::string, PluginDependencySpec> resolved;
        std::map<std::string, std::vector<std::string>> dependency_graph;
        for (const auto& dependency : composite.dependencies) {
            dependency_graph[root_dependency_key].push_back(
                dependency_identity(dependency.plugin_id, dependency.version));
        }

        std::size_t bundled_count = 0;
        std::size_t pending_index = 0;
        while (pending_index < pending.size()) {
            const auto [dependency, depth] = pending[pending_index++];
            const auto dependency_key =
                dependency_identity(dependency.plugin_id, dependency.version);
            if (dependency_key == root_dependency_key) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kInvalidArgument,
                    "composite dependency graph contains a cycle to the root package",
                    dependency_key, "Remove recursive package dependencies."));
            }
            if (depth > options.max_dependency_depth) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kResourceExhausted,
                    "composite dependency depth exceeds build budget",
                    dependency_key, "Flatten or split the dependency graph."));
            }
            const auto resolved_it = resolved.find(dependency_key);
            if (resolved_it != resolved.end()) {
                if (resolved_it->second.package_digest != dependency.package_digest ||
                    resolved_it->second.interface_hash != dependency.interface_hash) {
                    return Result<ApkgPackage>::Error(sdk_status(
                        ErrorCode::kPluginVersionMismatch,
                        "dependency graph binds one plugin version to conflicting facts",
                        dependency_key,
                        "Use one immutable package digest and interface hash per version."));
                }
                continue;
            }
            const OrderedJson* match = nullptr;
            for (const auto& entry : registry["packages"]) {
                if (!entry.is_object() ||
                    entry.value("plugin_id", "") != dependency.plugin_id ||
                    entry.value("plugin_version", "") != dependency.version) {
                    continue;
                }
                if (match != nullptr) {
                    return Result<ApkgPackage>::Error(sdk_status(
                        ErrorCode::kCacheCorrupt,
                        "dependency store contains duplicate package identities",
                        "registry.json.packages",
                        "Rebuild the plugin registry before bundling."));
                }
                match = &entry;
            }
            if (match == nullptr) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kPluginNotFound, "locked dependency is not installed",
                    dependency.plugin_id,
                    "Install the exact dependency before using --bundle-dependencies."));
            }
            if (match->value("package_digest", "") != dependency.package_digest) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kPluginVersionMismatch,
                    "installed dependency digest does not match dependency lock",
                    dependency.plugin_id,
                    "Install the exact locked dependency version and digest."));
            }
            bool interface_match = false;
            if (match->contains("interfaces") && (*match)["interfaces"].is_array()) {
                for (const auto& interface_entry : (*match)["interfaces"]) {
                    interface_match = interface_match ||
                        (interface_entry.is_object() &&
                         interface_entry.value("interface_hash", "") ==
                             dependency.interface_hash);
                }
            }
            if (!interface_match) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kPluginVersionMismatch,
                    "installed dependency interface hash does not match dependency lock",
                    dependency.plugin_id,
                    "Rebuild the composite against the installed dependency interface."));
            }
            const auto install_root = io::path_from_utf8(
                match->value("install_root", std::string{}));
            if (!std::filesystem::is_directory(install_root, ec) || ec ||
                !path_is_within(install_root, store_root)) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kCacheCorrupt,
                    "dependency install root is missing or escapes the plugin store",
                    dependency.plugin_id,
                    "Repair the plugin store before bundling."));
            }
            if (++bundled_count > options.max_package_count) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kResourceExhausted, "composite package count exceeds budget",
                    "dependencies", "Reduce the dependency graph size."));
            }
            const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
            const auto temporary_archive = std::filesystem::temp_directory_path() /
                ("openocean-composite-dependency-" + std::to_string(nonce) + "-" +
                 std::to_string(bundled_count) + ".apkg");
            std::filesystem::remove(temporary_archive, ec);
            auto packed = pack_apkg_archive(install_root, temporary_archive);
            if (packed.is_error()) {
                std::filesystem::remove(temporary_archive, ec);
                return Result<ApkgPackage>::Error(packed.status());
            }
            if (packed.value().package_digest != dependency.package_digest) {
                std::filesystem::remove(temporary_archive, ec);
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kCacheCorrupt,
                    "bundled dependency changed after registry validation",
                    dependency.plugin_id,
                    "Reinstall the dependency from a validated APKG."));
            }
            const auto package_spec_it = std::find_if(
                packed.value().files.begin(), packed.value().files.end(),
                [](const GeneratedFile& file) {
                    return rel_string(file.relative_path) == "package-spec.json";
                });
            if (package_spec_it != packed.value().files.end()) {
                auto dependency_spec =
                    plugin_package_spec_from_json(package_spec_it->content);
                if (dependency_spec.is_error()) {
                    std::filesystem::remove(temporary_archive, ec);
                    return Result<ApkgPackage>::Error(dependency_spec.status());
                }
                if (dependency_spec.value().execution.kind ==
                        PackageExecutionKind::kBlueprintProgram &&
                    dependency_spec.value().execution.composite.has_value()) {
                    for (const auto& transitive :
                         dependency_spec.value().execution.composite->dependencies) {
                        dependency_graph[dependency_key].push_back(
                            dependency_identity(transitive.plugin_id,
                                                transitive.version));
                        pending.emplace_back(transitive, depth + 1U);
                    }
                }
            }
            auto archive_content = read_binary_file_content(temporary_archive);
            std::filesystem::remove(temporary_archive, ec);
            if (archive_content.empty()) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kIoError, "bundled dependency archive is empty",
                    dependency.plugin_id, "Retry the composite build."));
            }
            const auto archive_size = static_cast<std::uint64_t>(archive_content.size());
            if (archive_size > options.max_total_uncompressed_bytes - bundled_bytes) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kResourceExhausted,
                    "bundled dependency bytes exceed aggregate budget",
                    "dependencies", "Reduce bundled dependencies or use reference mode."));
            }
            bundled_bytes += archive_size;
            resolved.emplace(dependency_key, dependency);
            build_options.additional_files.push_back(GeneratedFile{
                GeneratedFileKind::kBundledPackage,
                std::filesystem::path("dependencies") /
                    (safe_token(dependency.plugin_id) + "-" +
                     safe_token(dependency.version) + ".apkg"),
                std::move(archive_content),
            });
        }

        std::map<std::string, int> visit_state;
        std::function<Status(const std::string&)> visit_dependency;
        visit_dependency = [&](const std::string& key) -> Status {
            const auto state = visit_state[key];
            if (state == 1) {
                return sdk_status(ErrorCode::kInvalidArgument,
                                  "composite dependency graph contains a cycle",
                                  key, "Remove recursive package dependencies.");
            }
            if (state == 2) return Status::Ok();
            visit_state[key] = 1;
            const auto graph_it = dependency_graph.find(key);
            if (graph_it != dependency_graph.end()) {
                for (const auto& child : graph_it->second) {
                    auto status = visit_dependency(child);
                    if (!status.ok()) return status;
                }
            }
            visit_state[key] = 2;
            return Status::Ok();
        };
        auto graph_status = visit_dependency(root_dependency_key);
        if (!graph_status.ok()) {
            return Result<ApkgPackage>::Error(std::move(graph_status));
        }
    }

    auto package = build_sdk_package_from_spec(
        spec.plugin.spec, SdkExecutorKind::kBlueprintProgram, {}, false,
        spec.plugin.sdk_log);
    package.license_text = spec.plugin.license_text;
    package.certification_fault_fixture = spec.plugin.certification_fault_fixture;
    package.package_spec_json = plugin_package_spec_to_json(spec).dump();

    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto staging = std::filesystem::temp_directory_path() /
        ("openocean-composite-build-" + std::to_string(nonce) + ".apkg");
    std::filesystem::remove_all(staging, ec);
    auto built = build_apkg_package(package, staging, build_options);
    if (built.is_error()) {
        std::filesystem::remove_all(staging, ec);
        return built;
    }
    auto packed = pack_apkg_archive(staging, archive_path);
    std::filesystem::remove_all(staging, ec);
    return packed;
}

[[nodiscard]] Result<std::filesystem::path> extract_apkg_archive(
    const std::filesystem::path& archive_path) {
    const auto staging = archive_staging_path(archive_path);
    std::error_code ec;
    std::filesystem::create_directories(staging, ec);
    if (ec) {
        return Result<std::filesystem::path>::Error(sdk_status(
            ErrorCode::kIoError, "failed to create APKG extraction staging directory",
            "archive_path", "Verify temporary directory permissions."));
    }
    archive* reader = archive_read_new();
    archive_read_support_format_zip(reader);
    archive_read_support_filter_all(reader);
#ifdef _WIN32
    const auto archive_open_result =
        archive_read_open_filename_w(reader, archive_path.c_str(), 10240);
#else
    const auto archive_open_result =
        archive_read_open_filename(reader, archive_path.c_str(), 10240);
#endif
    if (archive_open_result != ARCHIVE_OK) {
        auto status = archive_status("failed to open compressed APKG", reader);
        archive_read_free(reader);
        std::filesystem::remove_all(staging, ec);
        return Result<std::filesystem::path>::Error(std::move(status));
    }

    std::set<std::string> paths;
    std::uint64_t total_bytes = 0;
    std::size_t entries = 0;
    archive_entry* entry = nullptr;
    while (archive_read_next_header(reader, &entry) == ARCHIVE_OK) {
        const char* raw = archive_entry_pathname_utf8(entry);
        const std::filesystem::path relative =
            raw == nullptr ? std::filesystem::path{} : io::path_from_utf8(raw);
        const auto key = rel_string(relative.lexically_normal());
        const auto type = archive_entry_filetype(entry);
        const auto declared_size = archive_entry_size(entry);
        if (raw == nullptr || key.empty() || unsafe_relative_path(relative) ||
            type != AE_IFREG || archive_entry_symlink(entry) != nullptr ||
            archive_entry_hardlink(entry) != nullptr || !paths.insert(key).second ||
            ++entries > kMaxApkgArchiveEntries || declared_size < 0 ||
            total_bytes + static_cast<std::uint64_t>(declared_size) > kMaxApkgArchiveBytes) {
            archive_read_close(reader);
            archive_read_free(reader);
            std::filesystem::remove_all(staging, ec);
            return Result<std::filesystem::path>::Error(sdk_status(
                ErrorCode::kInvalidArgument,
                "compressed APKG contains an unsafe or unsupported entry",
                key.empty() ? "archive.entry" : key,
                "Use unique regular relative files within APKG limits."));
        }
        total_bytes += static_cast<std::uint64_t>(declared_size);
        const auto output = staging / relative.lexically_normal();
        std::filesystem::create_directories(output.parent_path(), ec);
        if (ec) break;
        std::ofstream stream(output, std::ios::binary | std::ios::trunc);
        if (!stream.is_open()) {
            ec = std::make_error_code(std::errc::io_error);
            break;
        }
        std::array<char, 16384> buffer{};
        la_ssize_t count = 0;
        while ((count = archive_read_data(reader, buffer.data(), buffer.size())) > 0) {
            stream.write(buffer.data(), count);
            if (!stream.good()) {
                ec = std::make_error_code(std::errc::io_error);
                break;
            }
        }
        if (count < 0 || ec) break;
    }
    archive_read_close(reader);
    archive_read_free(reader);
    if (ec || entries == 0) {
        std::filesystem::remove_all(staging, ec);
        return Result<std::filesystem::path>::Error(sdk_status(
            ErrorCode::kIoError, "failed to extract compressed APKG",
            "archive_path", "Rebuild the archive and verify temporary storage."));
    }
    return Result<std::filesystem::path>::Ok(staging);
}

Result<ApkgPackage> inspect_apkg_package(const std::filesystem::path& package_root) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(package_root, ec) && !ec) {
        auto extracted = extract_apkg_archive(package_root);
        if (extracted.is_error()) {
            return Result<ApkgPackage>::Error(extracted.status());
        }
        const auto staging = std::move(extracted).value();
        auto result = inspect_apkg_package(staging);
        std::filesystem::remove_all(staging, ec);
        if (result.ok()) result.value().package_root = package_root;
        return result;
    }
    if (!std::filesystem::exists(package_root, ec) ||
        !std::filesystem::is_directory(package_root, ec) ||
        ec) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kFileNotFound,
            ".apkg package root does not exist",
            "package_root",
            "Pass a generated .apkg directory package."));
    }

    auto package_text = read_text_file(package_root / "package.json",
                                       "package.json");
    if (package_text.is_error()) return Result<ApkgPackage>::Error(package_text.status());
    auto manifest_text = read_text_file(package_root / "manifest.json",
                                        "manifest.json");
    if (manifest_text.is_error()) return Result<ApkgPackage>::Error(manifest_text.status());
    auto digests_text = read_text_file(package_root / "digests.json",
                                       "digests.json");
    if (digests_text.is_error()) return Result<ApkgPackage>::Error(digests_text.status());

    const auto package_json = OrderedJson::parse(package_text.value(),
                                                nullptr,
                                                false);
    if (!package_json.is_object() ||
        package_json.value("format", "") != "openocean.apkg.directory.v1") {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kJsonSyntax,
            ".apkg package metadata is invalid",
            "package.json",
            "Regenerate package.json with the SDK builder."));
    }
    const auto digest_json = OrderedJson::parse(digests_text.value(),
                                               nullptr,
                                               false);
    if (!digest_json.is_object() ||
        digest_json.value("format", "") != "openocean.apkg.digests.v1" ||
        !digest_json.contains("files") ||
        !digest_json["files"].is_object()) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kJsonSyntax,
            ".apkg digest metadata is invalid",
            "digests.json",
            "Regenerate digests.json with the SDK builder."));
    }

    std::map<std::string, std::string> digests;
    std::vector<GeneratedFile> files;
    std::map<std::string, GeneratedFileKind> declared_kinds;
    if (package_json.contains("files") && package_json["files"].is_array()) {
        for (const auto& entry : package_json["files"]) {
            if (!entry.is_object()) continue;
            const auto path = entry.value("path", std::string{});
            const auto kind = generated_file_kind_from_string(
                entry.value("kind", std::string{}));
            if (path.empty() || kind == GeneratedFileKind::kUnknown ||
                !declared_kinds.emplace(path, kind).second) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kCacheCorrupt,
                    ".apkg file kind metadata is invalid or duplicated",
                    "package.json.files",
                    "Rebuild the package with the official builder."));
            }
        }
    }
    for (auto it = digest_json["files"].begin();
         it != digest_json["files"].end();
         ++it) {
        const std::filesystem::path rel = it.key();
        if (unsafe_relative_path(rel) || !it.value().is_string()) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kInvalidArgument,
                ".apkg digest entry is unsafe",
                "digests.json.files." + it.key(),
                "Use relative text file paths inside package digests."));
        }
        const auto expected = it.value().get<std::string>();
        const auto actual = digest_file(package_root / rel);
        if (actual.empty() || actual != expected) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kCacheCorrupt,
                ".apkg file digest mismatch",
                "digests.json.files." + it.key(),
                "Rebuild the .apkg package before installing it."));
        }
        auto file_text = read_text_file(package_root / rel,
                                        "digests.json.files." + it.key());
        if (file_text.is_error()) return Result<ApkgPackage>::Error(file_text.status());
        GeneratedFile file;
        if (rel == "package.json") {
            file.kind = GeneratedFileKind::kPackageMetadata;
        } else {
            const auto kind_it = declared_kinds.find(it.key());
            if (kind_it == declared_kinds.end()) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kCacheCorrupt,
                    ".apkg digest file is missing declared kind metadata",
                    "package.json.files",
                    "Rebuild the package with the official builder."));
            }
            file.kind = kind_it->second;
        }
        file.relative_path = rel;
        file.content = std::move(file_text).value();
        files.push_back(std::move(file));
        digests[it.key()] = expected;
    }

    files.push_back(GeneratedFile{GeneratedFileKind::kDigestJson,
                                  "digests.json",
                                  std::move(digests_text).value()});

    const auto expected_package_digest =
        digest_json.value("package_digest", std::string{});
    const auto actual_package_digest = package_digest(digests);
    if (expected_package_digest.empty() ||
        expected_package_digest != actual_package_digest) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kCacheCorrupt,
            ".apkg package digest mismatch",
            "digests.json.package_digest",
            "Rebuild the .apkg package before installing it."));
    }

    auto manifest = PluginManifest::from_json(manifest_text.value());
    PluginManifestValidator validator;
    if (!validator.validate(manifest).ok()) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kPluginError,
            ".apkg manifest failed validation",
            "manifest.json",
            "Fix the plugin manifest before installing the package."));
    }

    if (package_json.value("stable_abi_version", "") != wire::kStableAbiVersion ||
        package_json.value("payload_encoding", "") != wire::kStablePayloadEncoding) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kPluginVersionMismatch,
            ".apkg stable ABI metadata is unsupported",
            "package.json.stable_abi_version",
            "Rebuild the package with OpenOcean stable ABI v1 metadata."));
    }
    const auto interfaces_it = package_json.find("interfaces");
    if (interfaces_it == package_json.end() || !interfaces_it->is_array() ||
        interfaces_it->empty()) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kFieldMissing,
            ".apkg package is missing stable interface metadata",
            "package.json.interfaces",
            "Regenerate the package so every payload schema has an interface hash."));
    }
    for (std::size_t i = 0; i < interfaces_it->size(); ++i) {
        const auto& entry = (*interfaces_it)[i];
        const auto field_path =
            "package.json.interfaces[" + std::to_string(i) + "]";
        if (!entry.is_object()) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kTypeMismatch,
                ".apkg interface entry must be an object",
                field_path,
                "Use schema_id/schema_version/interface_hash/path for interface entries."));
        }
        const auto path = entry.value("path", std::string{});
        const auto schema_id = entry.value("schema_id", std::string{});
        const auto schema_version = entry.value("schema_version", std::string{});
        const auto interface_hash = entry.value("interface_hash", std::string{});
        if (path.empty() || schema_id.empty() || schema_version.empty() ||
            interface_hash.empty()) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kFieldMissing,
                ".apkg interface entry is incomplete",
                field_path,
                "Record schema id, version, interface hash, and interface file path."));
        }
        const std::filesystem::path rel = path;
        if (unsafe_relative_path(rel) || digests.find(path) == digests.end()) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kInvalidArgument,
                ".apkg interface path is not covered by digests",
                field_path + ".path",
                "Only reference generated interface files inside the package."));
        }
        auto interface_text = read_text_file(package_root / rel,
                                            field_path + ".path");
        if (interface_text.is_error()) {
            return Result<ApkgPackage>::Error(interface_text.status());
        }
        const auto interface_json = OrderedJson::parse(interface_text.value(),
                                                      nullptr,
                                                      false);
        if (!interface_json.is_object() ||
            interface_json.value("format", "") != "openocean.stable_interface.v1" ||
            interface_json.value("stable_abi_version", "") != wire::kStableAbiVersion ||
            interface_json.value("payload_encoding", "") != wire::kStablePayloadEncoding ||
            interface_json.value("schema_id", "") != schema_id ||
            interface_json.value("schema_version", "") != schema_version ||
            interface_json.value("interface_hash", "") != interface_hash ||
            !interface_json.contains("canonical_schema") ||
            !interface_json["canonical_schema"].is_object()) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kPluginVersionMismatch,
                ".apkg interface metadata does not match package index",
                field_path,
                "Rebuild the package from the same interface_bind declaration."));
        }
    }

    ApkgPackage inspected;
    inspected.package_root = package_root;
    inspected.manifest = std::move(manifest);
    inspected.files = std::move(files);
    inspected.file_digests = std::move(digests);
    inspected.package_digest = actual_package_digest;
    return Result<ApkgPackage>::Ok(std::move(inspected));
}

Result<InstalledPluginPackage> install_single_apkg_package(
    const std::filesystem::path& package_root,
    const PluginInstallOptions& options) {
    if (options.plugin_store_root.empty()) {
        return Result<InstalledPluginPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument,
            "plugin store root is required",
            "plugin_store_root",
            "Pass a writable plugin store root for SDK installation."));
    }

    std::error_code ec;
    const auto plugin_store_root =
        std::filesystem::absolute(options.plugin_store_root, ec).lexically_normal();
    if (ec || plugin_store_root.empty()) {
        return Result<InstalledPluginPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument,
            "plugin store root could not be resolved to an absolute path",
            "plugin_store_root",
            "Pass a valid local plugin store path."));
    }

    auto inspected = inspect_apkg_package(package_root);
    if (inspected.is_error()) return Result<InstalledPluginPackage>::Error(inspected.status());
    auto package = std::move(inspected).value();

    const auto plugin_dir = safe_token(package.manifest.plugin_id);
    const auto version_dir = safe_token(package.manifest.version);
    const auto install_root = plugin_store_root / plugin_dir / version_dir;

    const bool replacing = std::filesystem::exists(install_root, ec) && !ec;
    if (replacing) {
        if (options.mode == PluginInstallMode::kRejectExisting) {
            return Result<InstalledPluginPackage>::Error(sdk_status(
                ErrorCode::kPluginVersionMismatch,
                "plugin package version is already installed",
                "plugin_id",
                "Install a different plugin version or explicitly choose replacement outside SDK v1 defaults."));
        }
    }

    const auto staging_parent = plugin_store_root / ".staging";
    const auto transaction_token =
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto staging_root = staging_parent / ("i-" + transaction_token);
    std::filesystem::create_directories(staging_root, ec);
    if (ec) {
        return Result<InstalledPluginPackage>::Error(sdk_status(
            ErrorCode::kIoError,
            "failed to create isolated plugin staging root",
            io::path_to_utf8(staging_root),
            "Choose a writable plugin store root."));
    }

    for (const auto& file : package.files) {
        if (unsafe_relative_path(file.relative_path)) {
            std::filesystem::remove_all(staging_root, ec);
            return Result<InstalledPluginPackage>::Error(sdk_status(
                ErrorCode::kInvalidArgument,
                "SDK package contains unsafe install path",
                rel_string(file.relative_path),
                "Rebuild the package with safe relative paths."));
        }
        auto status = write_generated_file(staging_root, file);
        if (!status.ok()) {
            std::filesystem::remove_all(staging_root, ec);
            return Result<InstalledPluginPackage>::Error(std::move(status));
        }
    }

    const auto registry_path = plugin_store_root / "registry.json";
    OrderedJson registry;
    auto registry_text = read_text_file(registry_path, "registry.json");
    if (registry_text.ok()) {
        registry = OrderedJson::parse(registry_text.value(), nullptr, false);
        if (!registry.is_object()) registry = OrderedJson::object();
    } else {
        registry = OrderedJson::object();
    }
    if (!registry.contains("format")) registry["format"] = "openocean.plugin_store.v1";
    if (!registry.contains("packages") || !registry["packages"].is_array()) {
        registry["packages"] = OrderedJson::array();
    }

    OrderedJson package_metadata = OrderedJson::object();
    const auto metadata_file = std::find_if(package.files.begin(), package.files.end(),
        [](const GeneratedFile& file) { return rel_string(file.relative_path) == "package.json"; });
    if (metadata_file != package.files.end()) {
        package_metadata = OrderedJson::parse(metadata_file->content, nullptr, false);
        if (!package_metadata.is_object()) package_metadata = OrderedJson::object();
    }

    OrderedJson retained_packages = OrderedJson::array();
    bool registry_match_found = false;
    for (const auto& entry : registry["packages"]) {
        const bool matches = entry.is_object() &&
            entry.value("plugin_id", "") == package.manifest.plugin_id &&
            entry.value("plugin_version", "") == package.manifest.version;
        registry_match_found = registry_match_found || matches;
        if (matches && options.mode == PluginInstallMode::kRejectExisting) {
            return Result<InstalledPluginPackage>::Error(sdk_status(
                ErrorCode::kPluginVersionMismatch,
                "plugin package version is already registered",
                "registry.json.packages",
                "Install a different plugin version or use a clean plugin store."));
        }
        if (matches && options.mode == PluginInstallMode::kEnsureExisting) {
            std::filesystem::remove_all(staging_root, ec);
            if (!replacing ||
                entry.value("package_digest", "") != package.package_digest) {
                return Result<InstalledPluginPackage>::Error(sdk_status(
                    ErrorCode::kPluginVersionMismatch,
                    "installed plugin identity does not match the immutable package digest",
                    "registry.json.packages",
                    "Use a new plugin version or repair the plugin store explicitly."));
            }
            InstalledPluginPackage installed;
            installed.install_root = install_root;
            installed.manifest = package.manifest;
            installed.package_digest = package.package_digest;
            installed.generation = entry.value("generation", std::uint64_t{0});
            installed.already_installed = true;
            return Result<InstalledPluginPackage>::Ok(std::move(installed));
        }
        if (!matches) retained_packages.push_back(entry);
    }
    if (options.mode == PluginInstallMode::kEnsureExisting && replacing &&
        !registry_match_found) {
        std::filesystem::remove_all(staging_root, ec);
        return Result<InstalledPluginPackage>::Error(sdk_status(
            ErrorCode::kCacheCorrupt,
            "plugin install directory exists without a matching registry entry",
            io::path_to_utf8(install_root),
            "Repair the plugin store before ensuring bundled packages."));
    }
    registry["packages"] = std::move(retained_packages);
    const auto previous_generation = registry.value("generation", std::uint64_t{0});
    if (previous_generation == std::numeric_limits<std::uint64_t>::max()) {
        std::filesystem::remove_all(staging_root, ec);
        return Result<InstalledPluginPackage>::Error(sdk_status(
            ErrorCode::kResourceExhausted,
            "plugin store generation is exhausted",
            "registry.json.generation",
            "Create a new plugin store and reinstall validated packages."));
    }
    const auto store_generation = previous_generation + 1U;
    registry["generation"] = store_generation;

    std::filesystem::create_directories(install_root.parent_path(), ec);
    const auto backup_root = staging_parent / ("b-" + transaction_token);
    if (replacing) {
        std::filesystem::remove_all(backup_root, ec);
        ec.clear();
        std::filesystem::rename(install_root, backup_root, ec);
        if (ec) {
            std::filesystem::remove_all(staging_root, ec);
            return Result<InstalledPluginPackage>::Error(sdk_status(
                ErrorCode::kIoError, "failed to stage existing plugin replacement",
                io::path_to_utf8(install_root),
                "Close plugin files and retry installation."));
        }
    }
    std::filesystem::rename(staging_root, install_root, ec);
    if (ec) {
        if (replacing) {
            std::error_code restore_ec;
            std::filesystem::rename(backup_root, install_root, restore_ec);
        }
        std::filesystem::remove_all(staging_root, ec);
        return Result<InstalledPluginPackage>::Error(sdk_status(
            ErrorCode::kIoError, "failed to atomically publish plugin package",
            io::path_to_utf8(install_root),
            "Verify plugin store permissions and retry."));
    }
    const auto rollback_install = [&] {
        std::error_code rollback_ec;
        std::filesystem::remove_all(install_root, rollback_ec);
        if (replacing && std::filesystem::exists(backup_root, rollback_ec)) {
            rollback_ec.clear();
            std::filesystem::rename(backup_root, install_root, rollback_ec);
        }
        std::filesystem::remove_all(staging_parent, rollback_ec);
    };
    const auto rollback_registry = [&] {
        std::error_code rollback_ec;
        if (registry_text.ok()) {
            (void)write_text_file(registry_path, registry_text.value());
        } else {
            std::filesystem::remove(registry_path, rollback_ec);
        }
    };

    OrderedJson registry_entry{
        {"plugin_id", package.manifest.plugin_id},
        {"plugin_version", package.manifest.version},
        {"abi_version", package.manifest.abi_version},
        {"install_root", io::path_to_utf8(install_root)},
        {"package_digest", package.package_digest},
        {"generation", store_generation},
    };
    registry_entry["stable_abi_version"] =
        package_metadata.value("stable_abi_version",
                               std::string(wire::kStableAbiVersion));
    registry_entry["payload_encoding"] =
        package_metadata.value("payload_encoding",
                               std::string(wire::kStablePayloadEncoding));
    registry_entry["interfaces"] =
        package_metadata.contains("interfaces") && package_metadata["interfaces"].is_array()
            ? package_metadata["interfaces"]
            : OrderedJson::array();
    registry_entry["sdk_log"] =
        package_metadata.contains("sdk_log") && package_metadata["sdk_log"].is_object()
            ? package_metadata["sdk_log"]
            : sdk_log_options_json({});
    registry["packages"].push_back(std::move(registry_entry));

    auto status = write_text_file(registry_path, registry.dump());
    if (!status.ok()) {
        rollback_install();
        return Result<InstalledPluginPackage>::Error(std::move(status));
    }

    std::uint64_t generation = store_generation;
    if (options.hot_reload != nullptr) {
        std::vector<PluginManifest> manifests;
        for (const auto& entry : registry["packages"]) {
            if (!entry.is_object()) continue;
            const auto root = io::path_from_utf8(
                entry.value("install_root", std::string{}));
            auto text = read_text_file(root / "manifest.json",
                                       "registry.json.packages.manifest");
            if (text.is_error()) continue;
            auto manifest = PluginManifest::from_json(text.value());
            if (!manifest.plugin_id.empty()) manifests.push_back(std::move(manifest));
        }
        if (!manifests.empty()) {
            auto installed_generation =
                options.hot_reload->install_generation(std::move(manifests));
            if (installed_generation.is_error()) {
                rollback_registry();
                rollback_install();
                return Result<InstalledPluginPackage>::Error(installed_generation.status());
            }
            if (installed_generation.value() != store_generation) {
                rollback_registry();
                rollback_install();
                return Result<InstalledPluginPackage>::Error(sdk_status(
                    ErrorCode::kPluginVersionMismatch,
                    "plugin store and hot reload generations diverged",
                    "registry.json.generation",
                    "Reopen the Engine against a clean plugin store."));
            }
        }
    }

    std::filesystem::remove_all(backup_root, ec);
    std::filesystem::remove_all(staging_parent, ec);

    InstalledPluginPackage installed;
    installed.install_root = install_root;
    installed.manifest = std::move(package.manifest);
    installed.package_digest = std::move(package.package_digest);
    installed.generation = generation;
    return Result<InstalledPluginPackage>::Ok(std::move(installed));
}

namespace {

struct CompositeInstallCandidate {
    ApkgPackage package;
    std::filesystem::path source_path;
    bool is_root = false;
};

[[nodiscard]] std::string package_identity(std::string_view plugin_id,
                                           std::string_view version) {
    return std::string(plugin_id) + "@" + std::string(version);
}

[[nodiscard]] const GeneratedFile* package_file(const ApkgPackage& package,
                                                std::string_view path) {
    const auto it = std::find_if(package.files.begin(), package.files.end(),
                                 [&](const GeneratedFile& file) {
                                     return rel_string(file.relative_path) == path;
                                 });
    return it == package.files.end() ? nullptr : &(*it);
}

[[nodiscard]] bool package_has_interface_hash(const ApkgPackage& package,
                                               std::string_view interface_hash) {
    const auto* file = package_file(package, "package.json");
    if (file == nullptr) return false;
    const auto metadata = OrderedJson::parse(file->content, nullptr, false);
    if (!metadata.is_object() || !metadata.contains("interfaces") ||
        !metadata["interfaces"].is_array()) {
        return false;
    }
    return std::any_of(metadata["interfaces"].begin(),
                       metadata["interfaces"].end(),
                       [&](const OrderedJson& entry) {
                           return entry.is_object() &&
                               entry.value("interface_hash", "") == interface_hash;
                       });
}

[[nodiscard]] Result<OrderedJson> read_plugin_registry(
    const std::filesystem::path& store_root) {
    const auto registry_path = store_root / "registry.json";
    std::error_code ec;
    if (!std::filesystem::exists(registry_path, ec) || ec) {
        OrderedJson empty{
            {"format", "openocean.plugin_store.v1"},
            {"generation", 0U},
            {"packages", OrderedJson::array()},
        };
        return Result<OrderedJson>::Ok(std::move(empty));
    }
    auto text = read_text_file(registry_path, "registry.json");
    if (text.is_error()) return Result<OrderedJson>::Error(text.status());
    auto registry = OrderedJson::parse(text.value(), nullptr, false);
    if (!registry.is_object() ||
        registry.value("format", "") != "openocean.plugin_store.v1" ||
        !registry.contains("packages") || !registry["packages"].is_array()) {
        return Result<OrderedJson>::Error(sdk_status(
            ErrorCode::kCacheCorrupt, "plugin store registry is malformed",
            "registry.json", "Repair the registry before installing packages."));
    }
    return Result<OrderedJson>::Ok(std::move(registry));
}

[[nodiscard]] const OrderedJson* registry_package(
    const OrderedJson& registry,
    std::string_view plugin_id,
    std::string_view version) {
    const OrderedJson* match = nullptr;
    for (const auto& entry : registry["packages"]) {
        if (!entry.is_object() || entry.value("plugin_id", "") != plugin_id ||
            entry.value("plugin_version", "") != version) {
            continue;
        }
        if (match != nullptr) return nullptr;
        match = &entry;
    }
    return match;
}

}  // namespace

Result<InstalledPluginPackage> install_apkg_package(
    const std::filesystem::path& package_root,
    const PluginInstallOptions& options) {
    if (options.plugin_store_root.empty()) {
        return Result<InstalledPluginPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument, "plugin store root is required",
            "plugin_store_root", "Pass a writable plugin store root."));
    }
    std::error_code ec;
    const auto store_root =
        std::filesystem::absolute(options.plugin_store_root, ec).lexically_normal();
    if (ec || store_root.empty()) {
        return Result<InstalledPluginPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument, "plugin store root is invalid",
            "plugin_store_root", "Pass a valid local plugin store path."));
    }

    auto root_package = inspect_apkg_package(package_root);
    if (root_package.is_error()) {
        return Result<InstalledPluginPackage>::Error(root_package.status());
    }
    const auto* root_spec_file = package_file(root_package.value(), "package-spec.json");
    const bool has_bundled_dependencies = std::any_of(
        root_package.value().files.begin(), root_package.value().files.end(),
        [](const GeneratedFile& file) {
            return file.kind == GeneratedFileKind::kBundledPackage;
        });
    if (root_spec_file == nullptr && !has_bundled_dependencies) {
        return install_single_apkg_package(package_root, options);
    }
    if (root_spec_file != nullptr) {
        auto parsed_root_spec = plugin_package_spec_from_json(root_spec_file->content);
        if (parsed_root_spec.is_error()) {
            return Result<InstalledPluginPackage>::Error(parsed_root_spec.status());
        }
        if (parsed_root_spec.value().execution.kind !=
                PackageExecutionKind::kBlueprintProgram &&
            !has_bundled_dependencies) {
            return install_single_apkg_package(package_root, options);
        }
    }

    const auto transaction_token =
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto extraction_root = std::filesystem::temp_directory_path() /
        ("openocean-composite-install-" + transaction_token);
    std::filesystem::create_directories(extraction_root, ec);
    if (ec) {
        return Result<InstalledPluginPackage>::Error(sdk_status(
            ErrorCode::kIoError, "failed to create dependency validation staging root",
            "plugin_store_root", "Verify temporary directory permissions."));
    }
    const auto cleanup = [&] {
        std::error_code cleanup_ec;
        std::filesystem::remove_all(extraction_root, cleanup_ec);
    };

    std::map<std::string, CompositeInstallCandidate> candidates;
    std::vector<std::string> discovery_queue;
    CompositeInstallCandidate root_candidate;
    root_candidate.package = std::move(root_package).value();
    root_candidate.source_path = package_root;
    root_candidate.is_root = true;
    const auto root_key = package_identity(root_candidate.package.manifest.plugin_id,
                                           root_candidate.package.manifest.version);
    candidates.emplace(root_key, std::move(root_candidate));
    discovery_queue.push_back(root_key);

    constexpr std::size_t kMaxCompositeInstallPackages = 256U;
    constexpr std::size_t kMaxCompositeInstallDepth = 16U;
    std::size_t queue_index = 0;
    while (queue_index < discovery_queue.size()) {
        const auto key = discovery_queue[queue_index++];
        const auto& candidate = candidates.at(key);
        for (const auto& file : candidate.package.files) {
            if (file.kind != GeneratedFileKind::kBundledPackage) continue;
            if (candidates.size() >= kMaxCompositeInstallPackages) {
                cleanup();
                return Result<InstalledPluginPackage>::Error(sdk_status(
                    ErrorCode::kResourceExhausted,
                    "composite dependency package count exceeds install budget",
                    "dependencies", "Reduce the bundled dependency graph."));
            }
            const auto nested_path = extraction_root /
                ("dependency-" + std::to_string(candidates.size()) + ".apkg");
            auto write_status = write_text_file(nested_path, file.content);
            if (!write_status.ok()) {
                cleanup();
                return Result<InstalledPluginPackage>::Error(std::move(write_status));
            }
            auto nested = inspect_apkg_package(nested_path);
            if (nested.is_error()) {
                cleanup();
                return Result<InstalledPluginPackage>::Error(nested.status());
            }
            const auto nested_key = package_identity(nested.value().manifest.plugin_id,
                                                     nested.value().manifest.version);
            const auto existing = candidates.find(nested_key);
            if (existing != candidates.end()) {
                if (existing->second.package.package_digest !=
                    nested.value().package_digest) {
                    cleanup();
                    return Result<InstalledPluginPackage>::Error(sdk_status(
                        ErrorCode::kPluginVersionMismatch,
                        "bundled dependencies contain the same version with different digests",
                        nested_key,
                        "Bundle one immutable digest for each plugin id and version."));
                }
                continue;
            }
            CompositeInstallCandidate nested_candidate;
            nested_candidate.package = std::move(nested).value();
            nested_candidate.source_path = nested_path;
            candidates.emplace(nested_key, std::move(nested_candidate));
            discovery_queue.push_back(nested_key);
        }
    }

    auto registry_result = read_plugin_registry(store_root);
    if (registry_result.is_error()) {
        cleanup();
        return Result<InstalledPluginPackage>::Error(registry_result.status());
    }
    auto registry = std::move(registry_result).value();

    std::map<std::string, int> visit_state;
    std::vector<std::string> install_order;
    std::set<std::string> referenced_bundles;
    std::function<Status(const std::string&, std::size_t)> visit;
    visit = [&](const std::string& key, std::size_t depth) -> Status {
        if (depth > kMaxCompositeInstallDepth) {
            return sdk_status(ErrorCode::kResourceExhausted,
                              "composite dependency depth exceeds install budget",
                              key, "Flatten or split the dependency graph.");
        }
        const auto state = visit_state[key];
        if (state == 1) {
            return sdk_status(ErrorCode::kInvalidArgument,
                              "composite dependency graph contains a cycle",
                              key, "Remove recursive package dependencies.");
        }
        if (state == 2) return Status::Ok();
        visit_state[key] = 1;

        const auto candidate_it = candidates.find(key);
        if (candidate_it == candidates.end()) {
            return sdk_status(ErrorCode::kPluginNotFound,
                              "dependency candidate is unavailable", key,
                              "Install or bundle the exact dependency.");
        }
        const auto* candidate_spec_file =
            package_file(candidate_it->second.package, "package-spec.json");
        std::optional<PluginPackageSpec> parsed_candidate_spec;
        if (candidate_spec_file != nullptr) {
            auto spec_result = plugin_package_spec_from_json(candidate_spec_file->content);
            if (spec_result.is_error()) return spec_result.status();
            parsed_candidate_spec = std::move(spec_result).value();
        }
        if (parsed_candidate_spec.has_value() &&
            parsed_candidate_spec->execution.kind ==
                PackageExecutionKind::kBlueprintProgram &&
            parsed_candidate_spec->execution.composite.has_value()) {
            for (const auto& dependency :
                 parsed_candidate_spec->execution.composite->dependencies) {
                const auto dependency_key =
                    package_identity(dependency.plugin_id, dependency.version);
                const auto bundled_it = candidates.find(dependency_key);
                if (bundled_it != candidates.end()) {
                    referenced_bundles.insert(dependency_key);
                    if (bundled_it->second.package.package_digest !=
                            dependency.package_digest ||
                        !package_has_interface_hash(bundled_it->second.package,
                                                    dependency.interface_hash)) {
                        return sdk_status(
                            ErrorCode::kPluginVersionMismatch,
                            "bundled dependency does not match the exact lock",
                            dependency_key,
                            "Rebuild the bundle from the locked package and interface.");
                    }
                    auto status = visit(dependency_key, depth + 1U);
                    if (!status.ok()) return status;
                    continue;
                }

                const auto* installed = registry_package(
                    registry, dependency.plugin_id, dependency.version);
                if (installed == nullptr ||
                    installed->value("package_digest", "") !=
                        dependency.package_digest) {
                    return sdk_status(ErrorCode::kPluginNotFound,
                                      "locked dependency is neither bundled nor installed",
                                      dependency_key,
                                      "Install the exact dependency or rebuild with bundling enabled.");
                }
                bool interface_match = false;
                if (installed->contains("interfaces") &&
                    (*installed)["interfaces"].is_array()) {
                    for (const auto& entry : (*installed)["interfaces"]) {
                        interface_match = interface_match ||
                            (entry.is_object() &&
                             entry.value("interface_hash", "") ==
                                 dependency.interface_hash);
                    }
                }
                if (!interface_match) {
                    return sdk_status(ErrorCode::kPluginVersionMismatch,
                                      "installed dependency interface hash drifted",
                                      dependency_key,
                                      "Install the exact locked interface.");
                }
            }
        }
        visit_state[key] = 2;
        install_order.push_back(key);
        return Status::Ok();
    };

    auto dependency_status = visit(root_key, 0U);
    if (!dependency_status.ok()) {
        cleanup();
        return Result<InstalledPluginPackage>::Error(std::move(dependency_status));
    }
    for (const auto& [key, candidate] : candidates) {
        if (!candidate.is_root && referenced_bundles.find(key) == referenced_bundles.end()) {
            cleanup();
            return Result<InstalledPluginPackage>::Error(sdk_status(
                ErrorCode::kInvalidArgument,
                "composite package contains an unreferenced bundled dependency",
                key, "Remove undeclared packages from the bundle."));
        }
    }

    std::vector<std::pair<std::string, std::string>> newly_installed;
    std::optional<InstalledPluginPackage> installed_root;
    for (const auto& key : install_order) {
        const auto& candidate = candidates.at(key);
        const auto* existing = registry_package(
            registry, candidate.package.manifest.plugin_id,
            candidate.package.manifest.version);
        if (existing != nullptr) {
            if (existing->value("package_digest", "") !=
                candidate.package.package_digest) {
                cleanup();
                return Result<InstalledPluginPackage>::Error(sdk_status(
                    ErrorCode::kPluginVersionMismatch,
                    "installed package identity conflicts with immutable bundle digest",
                    key, "Install the composite into a clean store or use a new version."));
            }
            if (candidate.is_root) {
                if (options.mode == PluginInstallMode::kEnsureExisting) {
                    InstalledPluginPackage ensured;
                    ensured.install_root = io::path_from_utf8(existing->value(
                        "install_root", std::string{}));
                    ensured.manifest = candidate.package.manifest;
                    ensured.package_digest = candidate.package.package_digest;
                    ensured.generation = existing->value(
                        "generation", std::uint64_t{0});
                    ensured.already_installed = true;
                    cleanup();
                    return Result<InstalledPluginPackage>::Ok(
                        std::move(ensured));
                }
                cleanup();
                return Result<InstalledPluginPackage>::Error(sdk_status(
                    ErrorCode::kPluginVersionMismatch,
                    "composite root package version is already installed",
                    key, "Build a new immutable version."));
            }
            continue;
        }

        auto installed = install_single_apkg_package(candidate.source_path, options);
        if (installed.is_error()) {
            for (auto it = newly_installed.rbegin(); it != newly_installed.rend(); ++it) {
                (void)uninstall_apkg_package(it->first, it->second, options);
            }
            cleanup();
            return Result<InstalledPluginPackage>::Error(installed.status());
        }
        newly_installed.emplace_back(installed.value().manifest.plugin_id,
                                     installed.value().manifest.version);
        if (candidate.is_root) installed_root = std::move(installed).value();
        auto refreshed = read_plugin_registry(store_root);
        if (refreshed.is_error()) {
            for (auto it = newly_installed.rbegin(); it != newly_installed.rend(); ++it) {
                (void)uninstall_apkg_package(it->first, it->second, options);
            }
            cleanup();
            return Result<InstalledPluginPackage>::Error(refreshed.status());
        }
        registry = std::move(refreshed).value();
    }

    cleanup();
    if (!installed_root.has_value()) {
        return Result<InstalledPluginPackage>::Error(sdk_status(
            ErrorCode::kInternal, "composite root package was not published",
            root_key, "Retry installation into a clean plugin store."));
    }
    return Result<InstalledPluginPackage>::Ok(std::move(*installed_root));
}

Result<RemovedPluginPackage> uninstall_apkg_package(
    std::string_view plugin_id,
    std::string_view plugin_version,
    const PluginInstallOptions& options) {
    if (options.plugin_store_root.empty()) {
        return Result<RemovedPluginPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument,
            "plugin store root is required",
            "plugin_store_root",
            "Pass the Engine-owned plugin store root."));
    }
    if (plugin_id.empty() || plugin_version.empty() || contains_nul(plugin_id) ||
        contains_nul(plugin_version)) {
        return Result<RemovedPluginPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument,
            "plugin identity is invalid",
            "plugin_id",
            "Provide a non-empty plugin id and version without NUL bytes."));
    }

    std::error_code ec;
    const auto plugin_store_root =
        std::filesystem::absolute(options.plugin_store_root, ec).lexically_normal();
    if (ec || plugin_store_root.empty()) {
        return Result<RemovedPluginPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument,
            "plugin store root could not be resolved to an absolute path",
            "plugin_store_root",
            "Pass a valid local plugin store path."));
    }

    const auto registry_path = plugin_store_root / "registry.json";
    auto registry_text = read_text_file(registry_path, "registry.json");
    if (registry_text.is_error()) {
        return Result<RemovedPluginPackage>::Error(registry_text.status());
    }
    auto registry = OrderedJson::parse(registry_text.value(), nullptr, false);
    if (!registry.is_object() ||
        registry.value("format", std::string{}) != "openocean.plugin_store.v1" ||
        !registry.contains("packages") || !registry["packages"].is_array()) {
        return Result<RemovedPluginPackage>::Error(sdk_status(
            ErrorCode::kCacheCorrupt,
            "plugin store registry is malformed",
            "registry.json",
            "Restore or rebuild the plugin store registry before uninstalling."));
    }

    OrderedJson retained = OrderedJson::array();
    std::optional<OrderedJson> removed_entry;
    for (const auto& entry : registry["packages"]) {
        const bool matches = entry.is_object() &&
            entry.value("plugin_id", std::string{}) == plugin_id &&
            entry.value("plugin_version", std::string{}) == plugin_version;
        if (matches) {
            if (removed_entry.has_value()) {
                return Result<RemovedPluginPackage>::Error(sdk_status(
                    ErrorCode::kCacheCorrupt,
                    "plugin store contains duplicate package identities",
                    "registry.json.packages",
                    "Rebuild the registry from installed package directories."));
            }
            removed_entry = entry;
        } else {
            retained.push_back(entry);
        }
    }
    if (!removed_entry.has_value()) {
        return Result<RemovedPluginPackage>::Error(sdk_status(
            ErrorCode::kPluginNotFound,
            "plugin package is not installed",
            "registry.json.packages",
            "Refresh the plugin list before uninstalling."));
    }

    const auto install_root = io::path_from_utf8(
        removed_entry->value("install_root", std::string{}));
    if (install_root.empty() || !std::filesystem::is_directory(install_root, ec) || ec ||
        !path_is_within(install_root, plugin_store_root)) {
        return Result<RemovedPluginPackage>::Error(sdk_status(
            ErrorCode::kCacheCorrupt,
            "registered plugin install root is missing or escapes the plugin store",
            "registry.json.packages.install_root",
            "Repair the registry without deleting arbitrary filesystem paths."));
    }

    const auto previous_generation = registry.value("generation", std::uint64_t{0});
    if (previous_generation == std::numeric_limits<std::uint64_t>::max()) {
        return Result<RemovedPluginPackage>::Error(sdk_status(
            ErrorCode::kResourceExhausted,
            "plugin store generation is exhausted",
            "registry.json.generation",
            "Create a new plugin store and reinstall validated packages."));
    }
    const auto generation = previous_generation + 1U;
    registry["packages"] = std::move(retained);
    registry["generation"] = generation;

    const auto staging_parent = plugin_store_root / ".staging";
    const auto transaction_token =
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto staged_removal = staging_parent / ("u-" + transaction_token);
    std::filesystem::create_directories(staging_parent, ec);
    if (ec) {
        return Result<RemovedPluginPackage>::Error(sdk_status(
            ErrorCode::kIoError,
            "failed to create uninstall staging directory",
            io::path_to_utf8(staging_parent),
            "Close plugin files and verify plugin store permissions."));
    }
    std::filesystem::rename(install_root, staged_removal, ec);
    if (ec) {
        std::filesystem::remove_all(staging_parent, ec);
        return Result<RemovedPluginPackage>::Error(sdk_status(
            ErrorCode::kIoError,
            "failed to stage plugin removal",
            io::path_to_utf8(install_root),
            "Stop active runs using this plugin and retry."));
    }

    const auto restore_install = [&] {
        std::error_code rollback_ec;
        std::filesystem::rename(staged_removal, install_root, rollback_ec);
        std::filesystem::remove_all(staging_parent, rollback_ec);
    };
    auto status = write_text_file(registry_path, registry.dump());
    if (!status.ok()) {
        restore_install();
        return Result<RemovedPluginPackage>::Error(std::move(status));
    }

    if (options.hot_reload != nullptr) {
        std::vector<PluginManifest> manifests;
        for (const auto& entry : registry["packages"]) {
            if (!entry.is_object()) continue;
            auto text = read_text_file(
                io::path_from_utf8(entry.value("install_root", std::string{})) /
                    "manifest.json",
                "registry.json.packages.manifest");
            if (text.is_error()) continue;
            auto manifest = PluginManifest::from_json(text.value());
            if (!manifest.plugin_id.empty()) manifests.push_back(std::move(manifest));
        }
        auto installed_generation = options.hot_reload->install_generation(
            std::move(manifests));
        if (installed_generation.is_error() ||
            installed_generation.value() != generation) {
            (void)write_text_file(registry_path, registry_text.value());
            restore_install();
            return Result<RemovedPluginPackage>::Error(
                installed_generation.is_error()
                    ? installed_generation.status()
                    : sdk_status(ErrorCode::kPluginVersionMismatch,
                                 "plugin store and hot reload generations diverged",
                                 "registry.json.generation",
                                 "Reopen the Engine against a clean plugin store."));
        }
    }

    std::filesystem::remove_all(staged_removal, ec);
    std::filesystem::remove_all(staging_parent, ec);

    RemovedPluginPackage removed;
    removed.plugin_id = std::string(plugin_id);
    removed.plugin_version = std::string(plugin_version);
    removed.former_install_root = install_root;
    removed.generation = generation;
    return Result<RemovedPluginPackage>::Ok(std::move(removed));
}

PluginSdkPackage build_arithmetic_example_plugin_package() {
    auto request = arithmetic_request_payload();
    auto result = arithmetic_result_payload();
    auto node = arithmetic_node();

    PluginSdkPackage package;
    package.spec = PluginSdkBuilder(owned(kArithmeticExamplePluginId),
                                    "OpenOcean Arithmetic SDK Example",
                                    owned(kArithmeticExamplePluginVersion))
        .abi_version("m14")
        .runtime_requirement(RuntimeRequirement{"openocean.runtime", ">=0.14"})
        .payload(request)
        .payload(result)
        .node(node)
        .build();

    package.export_result = export_editor_plugin(package.spec);
    package.stubs.descriptors = {
        build_cpp_sdk_stub_descriptor(package.spec),
        build_python_pydantic_stub_descriptor(package.spec, request, "SumRequestPayload"),
        build_python_pydantic_stub_descriptor(package.spec, result, "SumResultPayload"),
        build_command_executable_stub_descriptor(package.spec,
                                                 node,
                                                 "${OPENOCEAN_PLUGIN_EXECUTABLE}"),
    };
    package.stubs.validation = validate_stub_package(package.stubs);
    return package;
}

PluginSdkPackage build_core_chain_process_worker_package(std::string worker_entrypoint) {
    SdkLogOptions log;
    log.enabled = true;
    log.minimum_level = SdkLogLevel::kDebug;
    log.capture_stdout = true;
    log.capture_stderr = true;
    log.include_payload_summary = true;
    log.include_artifact_summary = true;
    log.max_bytes_per_run = 64ULL * 1024U;
    log.attributes = {
        {"gate", "core_chain_full_e2e"},
        {"worker_protocol", "openocean.process_worker.v3"},
    };

    CertificationFaultFixture fault_fixture;
    fault_fixture.healthy_payload_json = R"({"lhs":20,"rhs":22})";
    fault_fixture.cases = {
        CertificationFaultCase{"crash",
                               CertificationFaultKind::kWorkerCrash,
                               R"({"mode":"abrupt_exit"})",
                               1000,
                               1024ULL * 1024U},
        CertificationFaultCase{"timeout",
                               CertificationFaultKind::kRunTimeout,
                               R"({"mode":"sleep","ms":500})",
                               50,
                               1024ULL * 1024U},
        CertificationFaultCase{"bad-json",
                               CertificationFaultKind::kMalformedJson,
                               R"({"mode":"bad_json"})",
                               1000,
                               1024ULL * 1024U},
        CertificationFaultCase{"request-id",
                               CertificationFaultKind::kRequestIdMismatch,
                               R"({"mode":"mismatch"})",
                               1000,
                               1024ULL * 1024U},
        CertificationFaultCase{"output-limit",
                               CertificationFaultKind::kOutputLimit,
                               R"({"mode":"large_output","bytes":2048})",
                               1000,
                               256},
    };

    const auto packaged_worker = std::filesystem::path("runtime") /
                                 std::filesystem::path(worker_entrypoint).filename();
    auto builder = interface_bind(owned(kCoreChainPluginId),
                                  "OpenOcean CoreChain APKG Gate",
                                  owned(kCoreChainPluginVersion))
        .abi_version("openocean.process.abi.v1")
        .runtime_requirement(RuntimeRequirement{"openocean.runtime", ">=0.20"})
        .payload(core_chain_request_payload())
        .payload(core_chain_result_payload())
        .node(core_chain_node())
        .executor_kind(SdkExecutorKind::kProcessWorker)
        .shared_artifact_capability(false);
    builder.command_entrypoint(std::move(worker_entrypoint));
    builder.sdk_log(std::move(log));
    builder.certification_fault_fixture(std::move(fault_fixture));
    auto package = builder.build_package();
    PluginPackageSpec package_spec;
    package_spec.plugin = package;
    package_spec.nodes.push_back(PackageNodeContract{
        owned(kCoreChainNodeId), PluginNodeRole::kAlgorithm, std::nullopt,
        PluginNodeActivationMode::kExecAction});
    package_spec.execution.kind = PackageExecutionKind::kNativeWorker;
    package_spec.execution.entrypoint = rel_string(packaged_worker);
    package.package_spec_json = plugin_package_spec_to_json(package_spec).dump();
    return package;
}

}  // namespace openocean::plugin
