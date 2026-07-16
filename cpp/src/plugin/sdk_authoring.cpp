#include "openocean/plugin/sdk_authoring.hpp"

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/wire/stable_abi.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace openocean::plugin {

namespace {

using OrderedJson = nlohmann::ordered_json;

[[nodiscard]] std::string owned(std::string_view value) {
    return std::string(value);
}

[[nodiscard]] std::string rel_string(const std::filesystem::path& path) {
    return path.generic_string();
}

[[nodiscard]] std::string digest_text(std::string_view content) {
    hashing::HashBuilder builder;
    builder.update("openocean.sdk.file.v1");
    builder.update(content);
    return "xxh256:" + builder.finalize().to_hex();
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

[[nodiscard]] std::string role_for_kind(GeneratedFileKind kind) {
    switch (kind) {
    case GeneratedFileKind::kPackageMetadata:
        return "package_metadata";
    case GeneratedFileKind::kPackageSpec:
        return "package_spec";
    case GeneratedFileKind::kManifestJson:
        return "manifest";
    case GeneratedFileKind::kSchemaJson:
        return "payload_schema";
    case GeneratedFileKind::kInterfaceJson:
        return "stable_interface";
    case GeneratedFileKind::kEditorJson:
        return "editor_payload_json";
    case GeneratedFileKind::kEditorYaml:
        return "editor_payload_yaml";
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
        return "legal_license";
    case GeneratedFileKind::kDigestJson:
        return "digest";
    case GeneratedFileKind::kBlueprintAsset:
        return "blueprint_asset";
    case GeneratedFileKind::kDependencyLock:
        return "dependency_lock";
    case GeneratedFileKind::kBundledPackage:
        return "bundled_package";
    case GeneratedFileKind::kUnknown:
        break;
    }
    return "unknown";
}

[[nodiscard]] bool is_required_for_package(GeneratedFileKind kind) noexcept {
    switch (kind) {
    case GeneratedFileKind::kPackageSpec:
    case GeneratedFileKind::kManifestJson:
    case GeneratedFileKind::kSchemaJson:
    case GeneratedFileKind::kInterfaceJson:
    case GeneratedFileKind::kEditorJson:
    case GeneratedFileKind::kCppStub:
    case GeneratedFileKind::kPythonStub:
    case GeneratedFileKind::kCommandStub:
    case GeneratedFileKind::kProcessWorkerStub:
    case GeneratedFileKind::kSampleGraph:
    case GeneratedFileKind::kSamplePayload:
    case GeneratedFileKind::kBlueprintAsset:
    case GeneratedFileKind::kDependencyLock:
        return true;
    case GeneratedFileKind::kPackageMetadata:
    case GeneratedFileKind::kEditorYaml:
    case GeneratedFileKind::kRuntimeBinary:
    case GeneratedFileKind::kDeveloperLog:
    case GeneratedFileKind::kLicense:
    case GeneratedFileKind::kDigestJson:
    case GeneratedFileKind::kBundledPackage:
    case GeneratedFileKind::kUnknown:
        return false;
    }
    return false;
}

void read_schema_facts(SdkAuthoringArtifact& artifact,
                       const OrderedJson& json) {
    if (!json.is_object()) return;
    artifact.schema_id = json.value("schema_id", std::string{});
    artifact.schema_version = json.value("schema_version", std::string{});
}

void read_interface_facts(SdkAuthoringArtifact& artifact,
                          const OrderedJson& json,
                          contracts::ContractValidationResult& validation,
                          std::size_t index) {
    if (!json.is_object()) {
        add_error(validation,
                  "OO-SDK-AUTHORING-004",
                  "stable interface artifact must be a JSON object",
                  "artifacts[" + std::to_string(index) + "].content",
                  "Regenerate the interface metadata from the SDK package.");
        return;
    }
    artifact.schema_id = json.value("schema_id", std::string{});
    artifact.schema_version = json.value("schema_version", std::string{});
    artifact.interface_hash = json.value("interface_hash", std::string{});
    if (json.value("stable_abi_version", std::string{}) != wire::kStableAbiVersion) {
        add_error(validation,
                  "OO-SDK-AUTHORING-005",
                  "stable interface artifact uses an unsupported stable ABI version",
                  "artifacts[" + std::to_string(index) + "].stable_abi_version",
                  "Regenerate the package with the current OpenOcean SDK.");
    }
    if (json.value("payload_encoding", std::string{}) != wire::kStablePayloadEncoding) {
        add_error(validation,
                  "OO-SDK-AUTHORING-006",
                  "stable interface artifact uses an unsupported payload encoding",
                  "artifacts[" + std::to_string(index) + "].payload_encoding",
                  "Use the OpenOcean stable payload v1 encoding.");
    }
    if (artifact.schema_id.empty() || artifact.interface_hash.empty()) {
        add_error(validation,
                  "OO-SDK-AUTHORING-007",
                  "stable interface artifact is missing schema or hash facts",
                  "artifacts[" + std::to_string(index) + "]",
                  "Interface files must include schema_id, schema_version, and interface_hash.");
    }
}

void read_stub_facts(SdkAuthoringArtifact& artifact,
                     const OrderedJson& json,
                     contracts::ContractValidationResult& validation,
                     std::size_t index) {
    if (!json.is_object()) {
        add_error(validation,
                  "OO-SDK-AUTHORING-008",
                  "stub artifact must be a JSON object",
                  "artifacts[" + std::to_string(index) + "].content",
                  "Regenerate command/process stubs from the SDK package.");
        return;
    }
    artifact.protocol = json.value("protocol", std::string{});
    if (json.contains("node") && json["node"].is_object()) {
        const auto& node = json["node"];
        if (artifact.schema_id.empty() &&
            node.contains("input_schema_ids") &&
            node["input_schema_ids"].is_array() &&
            !node["input_schema_ids"].empty() &&
            node["input_schema_ids"].front().is_string()) {
            artifact.schema_id = node["input_schema_ids"].front().get<std::string>();
        }
    }
}

[[nodiscard]] SdkAuthoringArtifact artifact_from_file(
    const GeneratedFile& file,
    contracts::ContractValidationResult& validation,
    std::size_t index) {
    SdkAuthoringArtifact artifact;
    artifact.kind = file.kind;
    artifact.relative_path = file.relative_path;
    artifact.role = role_for_kind(file.kind);
    artifact.digest = digest_text(file.content);
    artifact.required_for_package = is_required_for_package(file.kind);

    if (file.kind == GeneratedFileKind::kSchemaJson ||
        file.kind == GeneratedFileKind::kInterfaceJson ||
        file.kind == GeneratedFileKind::kCommandStub ||
        file.kind == GeneratedFileKind::kProcessWorkerStub) {
        const auto json = OrderedJson::parse(file.content, nullptr, false);
        if (json.is_discarded()) {
            add_error(validation,
                      "OO-SDK-AUTHORING-009",
                      "generated JSON artifact cannot be parsed",
                      "artifacts[" + std::to_string(index) + "].content",
                      "Regenerate the SDK package artifact.");
            return artifact;
        }
        if (file.kind == GeneratedFileKind::kSchemaJson) {
            read_schema_facts(artifact, json);
        } else if (file.kind == GeneratedFileKind::kInterfaceJson) {
            read_interface_facts(artifact, json, validation, index);
        } else {
            read_stub_facts(artifact, json, validation, index);
        }
    }

    return artifact;
}

[[nodiscard]] std::filesystem::path schema_path(std::string_view schema_id) {
    return std::filesystem::path("schemas") / (safe_token(schema_id) + ".json");
}

[[nodiscard]] std::filesystem::path interface_path(std::string_view schema_id) {
    return std::filesystem::path("interfaces") / (safe_token(schema_id) + ".json");
}

[[nodiscard]] std::filesystem::path editor_json_path(std::string_view schema_id) {
    return std::filesystem::path("editor") / "payloads" /
           (safe_token(schema_id) + ".json");
}

[[nodiscard]] std::filesystem::path stub_path(const PluginStubDescriptor& descriptor) {
    const auto name = safe_token(descriptor.name);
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

void require_path(const std::set<std::string>& paths,
                  contracts::ContractValidationResult& validation,
                  const std::filesystem::path& path,
                  std::string field_path) {
    const auto text = rel_string(path);
    if (text.empty()) return;
    if (!paths.contains(text)) {
        add_error(validation,
                  "OO-SDK-AUTHORING-003",
                  "SDK authoring output is missing required generated file: " + text,
                  std::move(field_path),
                  "Regenerate SDK files before building or installing the package.");
    }
}

void validate_required_paths(const PluginSdkPackage& package,
                             const std::set<std::string>& paths,
                             contracts::ContractValidationResult& validation) {
    require_path(paths, validation, "manifest.json", "files.manifest");

    for (const auto& payload : package.export_result.payloads) {
        const auto base = "payloads." + payload.schema.schema_id;
        require_path(paths, validation, schema_path(payload.schema.schema_id), base + ".schema");
        require_path(paths, validation, interface_path(payload.schema.schema_id), base + ".interface");
        require_path(paths, validation, editor_json_path(payload.schema.schema_id), base + ".editor_json");
    }

    for (const auto& descriptor : package.stubs.descriptors) {
        require_path(paths,
                     validation,
                     stub_path(descriptor),
                     "stubs." + descriptor.name);
    }

    if (!package.spec.nodes.empty()) {
        require_path(paths, validation, "samples/graph.json", "samples.graph");
    }
    if (!package.spec.payloads.empty()) {
        require_path(paths, validation, "samples/input.json", "samples.input");
        require_path(paths, validation, "samples/test_payload.json", "samples.test_payload");
    }
    if (package.sdk_log.enabled) {
        require_path(paths, validation, "logs/README.md", "sdk_log.readme");
        require_path(paths,
                     validation,
                     "logs/openocean_sdk.log.example",
                     "sdk_log.example");
    }
}

}  // namespace

SdkAuthoringIndex build_sdk_authoring_index(
    const PluginSdkPackage& package,
    const std::vector<GeneratedFile>& files) {
    SdkAuthoringIndex index;
    index.plugin_id = package.spec.plugin_id;
    index.plugin_version = package.spec.version;
    index.stable_abi_version = owned(wire::kStableAbiVersion);
    index.payload_encoding = owned(wire::kStablePayloadEncoding);
    index.validation = validate_generated_files(files);

    if (!package.ok()) {
        add_error(index.validation,
                  "OO-SDK-AUTHORING-001",
                  "cannot build SDK authoring index for invalid package",
                  "package",
                  "Fix SDK package validation diagnostics first.");
    }

    std::set<std::string> paths;
    index.artifacts.reserve(files.size());
    for (std::size_t i = 0; i < files.size(); ++i) {
        paths.insert(rel_string(files[i].relative_path));
        index.artifacts.push_back(artifact_from_file(files[i], index.validation, i));
    }

    if (files.empty()) {
        add_error(index.validation,
                  "OO-SDK-AUTHORING-002",
                  "SDK authoring index requires at least one generated file",
                  "files",
                  "Call generate_sdk_files before building the authoring index.");
        return index;
    }

    validate_required_paths(package, paths, index.validation);
    return index;
}

const SdkAuthoringArtifact* find_authoring_artifact(
    const SdkAuthoringIndex& index,
    std::string_view relative_path) noexcept {
    const auto it = std::find_if(index.artifacts.begin(),
                                 index.artifacts.end(),
                                 [&](const auto& artifact) {
                                     return rel_string(artifact.relative_path) == relative_path;
                                 });
    return it == index.artifacts.end() ? nullptr : &(*it);
}

}  // namespace openocean::plugin
