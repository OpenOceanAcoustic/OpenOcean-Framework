#include "openocean/plugin/sdk.hpp"

#include <algorithm>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <utility>

#include "openocean/io/path_encoding.hpp"
#include "sdk_codegen.hpp"
#include "sdk_files.hpp"

namespace openocean::plugin {
using OrderedJson = nlohmann::ordered_json;
namespace sdk_detail {}
using namespace sdk_detail;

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

std::filesystem::path generated_stub_relative_path(const PluginStubDescriptor& descriptor) {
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

Result<nlohmann::ordered_json> plugin_stub_body(const PluginStubDescriptor& descriptor) {
    if (descriptor.body && !descriptor.body_json.empty())
        return Result<nlohmann::ordered_json>::Error(ErrorCode::kInvalidArgument,
                                                     "stub body has both object and legacy text");
    if (descriptor.body) {
        auto status = io::validate_json(nlohmann::json(*descriptor.body));
        if (!status.ok()) return Result<nlohmann::ordered_json>::Error(status);
        if (!descriptor.body->is_object())
            return Result<nlohmann::ordered_json>::Error(ErrorCode::kTypeMismatch,
                                                         "stub body must be an object");
        return Result<nlohmann::ordered_json>::Ok(*descriptor.body);
    }
    auto value = io::parse_json(descriptor.body_json);
    if (!value.ok()) return Result<nlohmann::ordered_json>::Error(value.status());
    if (!value.value().is_object())
        return Result<nlohmann::ordered_json>::Error(ErrorCode::kTypeMismatch,
                                                     "stub body must be an object");
    return Result<nlohmann::ordered_json>::Ok(nlohmann::ordered_json(value.value()));
}
Result<std::optional<nlohmann::ordered_json>> sdk_package_spec_object(
    const PluginSdkPackage& package) {
    using Output = Result<std::optional<nlohmann::ordered_json>>;
    if (package.package_spec && !package.package_spec_json.empty())
        return Output::Error(ErrorCode::kInvalidArgument,
                             "package spec has both object and legacy text");
    if (package.package_spec) {
        auto status = io::validate_json(nlohmann::json(*package.package_spec));
        if (!status.ok()) return Output::Error(status);
        if (!package.package_spec->is_object())
            return Output::Error(ErrorCode::kTypeMismatch, "package spec must be an object");
        return Output::Ok(package.package_spec);
    }
    if (package.package_spec_json.empty()) return Output::Ok(std::nullopt);
    auto value = io::parse_json(package.package_spec_json);
    if (!value.ok()) return Output::Error(value.status());
    if (!value.value().is_object())
        return Output::Error(ErrorCode::kTypeMismatch, "package spec must be an object");
    return Output::Ok(nlohmann::ordered_json(value.value()));
}

bool PluginStubDescriptor::operator==(const PluginStubDescriptor& rhs) const noexcept {
    return target == rhs.target && name == rhs.name && plugin_id == rhs.plugin_id &&
           plugin_version == rhs.plugin_version && manifest_node_id == rhs.manifest_node_id &&
           schema_id == rhs.schema_id && schema_version == rhs.schema_version &&
           entrypoint == rhs.entrypoint && transport == rhs.transport && protocol == rhs.protocol &&
           body_json == rhs.body_json && body == rhs.body && field_order == rhs.field_order &&
           requires_shared_artifacts == rhs.requires_shared_artifacts;
}

bool GeneratedFile::operator==(const GeneratedFile& rhs) const noexcept {
    return kind == rhs.kind && rel_string(relative_path) == rel_string(rhs.relative_path) &&
           content == rhs.content;
}

bool SdkLogOptions::operator==(const SdkLogOptions& rhs) const noexcept {
    return enabled == rhs.enabled && minimum_level == rhs.minimum_level &&
           capture_stdout == rhs.capture_stdout && capture_stderr == rhs.capture_stderr &&
           include_payload_summary == rhs.include_payload_summary &&
           include_artifact_summary == rhs.include_artifact_summary &&
           max_bytes_per_run == rhs.max_bytes_per_run &&
           rel_string(relative_log_path) == rel_string(rhs.relative_log_path) &&
           attributes == rhs.attributes;
}

SdkPayloadBuilder::SdkPayloadBuilder(std::string schema_id, std::string schema_version) {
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

SdkPayloadBuilder& SdkPayloadBuilder::field(std::string id, contracts::PayloadValueType type,
                                            bool required, std::size_t display_order) {
    EditorFieldSpec spec;
    spec.id = std::move(id);
    spec.display_name = spec.id;
    spec.type = type;
    spec.required = required;
    spec.display_order = display_order;
    return field(std::move(spec));
}

EditorPayloadSpec SdkPayloadBuilder::build() const { return spec_; }

EditorPayloadSpec opaque_json_payload(std::string schema_id, std::string schema_version,
                                      std::string field_id, std::string description) {
    EditorFieldSpec payload;
    payload.id = field_id.empty() ? "payload" : std::move(field_id);
    payload.display_name = payload.id;
    payload.type = contracts::PayloadValueType::kJson;
    payload.required = true;
    payload.description =
        description.empty() ? "Opaque JSON payload owned by the plugin." : std::move(description);
    payload.semantic_tags = {"openocean.sdk.payload_mode:opaque_json"};
    payload.display_order = 1;

    SdkPayloadBuilder builder(std::move(schema_id), std::move(schema_version));
    builder.description(payload.description);
    builder.field(std::move(payload));
    return builder.build();
}

EditorPayloadSpec artifact_payload(std::string schema_id, std::string schema_version,
                                   std::string field_id, std::string description) {
    EditorFieldSpec artifact;
    artifact.id = field_id.empty() ? "artifact" : std::move(field_id);
    artifact.display_name = artifact.id;
    artifact.type = contracts::PayloadValueType::kArtifactRef;
    artifact.required = true;
    artifact.description =
        description.empty()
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
    if (std::find(spec_.input_schema_ids.begin(), spec_.input_schema_ids.end(), schema_id) ==
        spec_.input_schema_ids.end())
        spec_.input_schema_ids.push_back(std::move(schema_id));
    return *this;
}

SdkNodeBuilder& SdkNodeBuilder::output_schema(std::string schema_id) {
    if (std::find(spec_.output_schema_ids.begin(), spec_.output_schema_ids.end(), schema_id) ==
        spec_.output_schema_ids.end())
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

EditorNodeSpec SdkNodeBuilder::build() const { return spec_; }

PluginSdkBuilder::PluginSdkBuilder(std::string plugin_id, std::string name, std::string version) {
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

namespace {
void merge_contract_payloads(EditorPluginSpec& plugin, const EditorNodeSpec& node) {
    for (const auto& payload : node.contract_payloads) {
        auto existing = std::find_if(
            plugin.payloads.begin(), plugin.payloads.end(),
            [&](const auto& candidate) { return candidate.schema_id == payload.schema_id; });
        if (existing == plugin.payloads.end()) {
            plugin.payloads.push_back(payload);
        } else if (export_editor_payload_json(*existing) != export_editor_payload_json(payload)) {
            throw std::invalid_argument("conflicting contract definition: " + payload.schema_id);
        }
    }
}
}  // namespace

PluginSdkBuilder& PluginSdkBuilder::node(EditorNodeSpec node) {
    merge_contract_payloads(spec_, node);
    spec_.nodes.push_back(std::move(node));
    return *this;
}

EditorPluginSpec PluginSdkBuilder::build() const { return spec_; }

InterfaceBindBuilder::InterfaceBindBuilder(std::string plugin_id, std::string name,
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

InterfaceBindBuilder& InterfaceBindBuilder::runtime_requirement(RuntimeRequirement requirement) {
    spec_.runtime_requirements.push_back(std::move(requirement));
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::payload(EditorPayloadSpec payload) {
    spec_.payloads.push_back(std::move(payload));
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::opaque_json_payload(std::string schema_id,
                                                                std::string schema_version,
                                                                std::string field_id,
                                                                std::string description) {
    return payload(
        openocean::plugin::opaque_json_payload(std::move(schema_id), std::move(schema_version),
                                               std::move(field_id), std::move(description)));
}

InterfaceBindBuilder& InterfaceBindBuilder::artifact_payload(std::string schema_id,
                                                             std::string schema_version,
                                                             std::string field_id,
                                                             std::string description) {
    return payload(
        openocean::plugin::artifact_payload(std::move(schema_id), std::move(schema_version),
                                            std::move(field_id), std::move(description)));
}

InterfaceBindBuilder& InterfaceBindBuilder::node(EditorNodeSpec node) {
    merge_contract_payloads(spec_, node);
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

InterfaceBindBuilder& InterfaceBindBuilder::node_role(std::string node_id, PluginNodeRole role) {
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

InterfaceBindBuilder& InterfaceBindBuilder::node_activation_mode(std::string node_id,
                                                                 PluginNodeActivationMode mode) {
    const auto it = std::find_if(package_nodes_.begin(), package_nodes_.end(),
                                 [&](const auto& item) { return item.node_id == node_id; });
    if (it == package_nodes_.end()) {
        package_nodes_.push_back(PackageNodeContract{std::move(node_id), PluginNodeRole::kAlgorithm,
                                                     std::nullopt, mode});
    } else {
        it->activation_mode = mode;
    }
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::exec_outcome(std::string node_id,
                                                         std::string outcome_id,
                                                         std::string display_name,
                                                         blueprint::ExecOutcomeClass outcome_class,
                                                         bool terminal_allowed) {
    auto it = std::find_if(package_nodes_.begin(), package_nodes_.end(),
                           [&](const auto& item) { return item.node_id == node_id; });
    if (it == package_nodes_.end()) {
        package_nodes_.push_back(PackageNodeContract{std::move(node_id),
                                                     PluginNodeRole::kAlgorithm,
                                                     std::nullopt,
                                                     PluginNodeActivationMode::kExecAction,
                                                     {}});
        it = std::prev(package_nodes_.end());
    }
    it->activation_mode = PluginNodeActivationMode::kExecAction;
    const auto existing = std::find_if(
        it->exec_outcomes.begin(), it->exec_outcomes.end(),
        [&](const PluginExecOutcomeContract& outcome) { return outcome.outcome_id == outcome_id; });
    PluginExecOutcomeContract outcome{std::move(outcome_id), std::move(display_name), outcome_class,
                                      terminal_allowed};
    if (existing == it->exec_outcomes.end()) {
        it->exec_outcomes.push_back(std::move(outcome));
    } else {
        *existing = std::move(outcome);
    }
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::adapter_contract(std::string node_id,
                                                             AdapterContract contract) {
    const auto it = std::find_if(package_nodes_.begin(), package_nodes_.end(),
                                 [&](const auto& item) { return item.node_id == node_id; });
    if (it == package_nodes_.end()) {
        package_nodes_.push_back(
            PackageNodeContract{std::move(node_id), PluginNodeRole::kAdapter, std::move(contract)});
    } else {
        it->role = PluginNodeRole::kAdapter;
        it->adapter = std::move(contract);
    }
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::native_worker(std::filesystem::path source_executable,
                                                          std::string package_entrypoint) {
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

InterfaceBindBuilder& InterfaceBindBuilder::python_worker(std::filesystem::path source_script,
                                                          std::string package_entrypoint) {
    executor_kind_ = SdkExecutorKind::kPythonPydantic;
    package_execution_.kind = PackageExecutionKind::kPythonWorker;
    package_execution_.source_executable = std::move(source_script);
    package_execution_.entrypoint = std::move(package_entrypoint);
    command_entrypoint_ = io::path_to_utf8(package_execution_.source_executable);
    return *this;
}

InterfaceBindBuilder& InterfaceBindBuilder::generic_cli(std::filesystem::path source_executable,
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

EditorPluginSpec InterfaceBindBuilder::build_spec() const { return spec_; }

PluginSdkPackage InterfaceBindBuilder::build_package() const {
    auto package = build_sdk_package_from_spec(spec_, executor_kind_, command_entrypoint_,
                                               shared_artifacts_, sdk_log_);
    package.certification_fault_fixture = certification_fault_fixture_;
    package.license_text = license_text_;
    if (package.certification_fault_fixture.has_value()) {
        package.stubs.validation.merge(
            validate_certification_fault_fixture(*package.certification_fault_fixture));
    }
    return package;
}

PluginPackageSpec InterfaceBindBuilder::build_package_spec() const {
    PluginPackageSpec out;
    out.plugin = build_package();
    if (std::any_of(spec_.nodes.begin(), spec_.nodes.end(),
                    [](const auto& node) {
                        return !node.input_ports.empty() || !node.output_ports.empty();
                    }) ||
        std::any_of(
            spec_.payloads.begin(), spec_.payloads.end(),
            [](const auto& payload) { return !payload.contract_package_closure.empty(); }) ||
        package_execution_.kind == PackageExecutionKind::kPythonWorker)
        out.format = std::string(kPluginPackageSpecV3Format);
    out.nodes = package_nodes_;
    if (out.nodes.empty()) {
        for (const auto& node_contract : spec_.nodes) {
            out.nodes.push_back(
                PackageNodeContract{node_contract.id, PluginNodeRole::kAlgorithm, std::nullopt});
        }
    }
    for (auto& node_contract : out.nodes) {
        if (node_contract.activation_mode != PluginNodeActivationMode::kExecAction) {
            node_contract.exec_outcomes.clear();
            continue;
        }
        const auto ensure_outcome = [&](PluginExecOutcomeContract required, std::size_t position) {
            // Explicit declarations own both their ID and semantic class. Never
            // overwrite a success named "failed" while supplying defaults.
            const auto found =
                std::find_if(node_contract.exec_outcomes.begin(), node_contract.exec_outcomes.end(),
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
        case PluginNodeRole::kAlgorithm:
            return "algorithm";
        case PluginNodeRole::kAdapter:
            return "adapter";
        case PluginNodeRole::kSource:
            return "source";
        case PluginNodeRole::kSink:
            return "sink";
        case PluginNodeRole::kVisualization:
            return "visualization";
        case PluginNodeRole::kUnknown:
            return "unknown";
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
        case PluginNodeActivationMode::kExecAction:
            return "exec_action";
        case PluginNodeActivationMode::kPureData:
            return "pure_data";
        case PluginNodeActivationMode::kUnknown:
            return "unknown";
    }
    return "unknown";
}

PluginNodeActivationMode plugin_node_activation_mode_from_string(std::string_view text) noexcept {
    if (text == "exec_action") return PluginNodeActivationMode::kExecAction;
    if (text == "pure_data") return PluginNodeActivationMode::kPureData;
    return PluginNodeActivationMode::kUnknown;
}

std::string_view to_string(PackageExecutionKind kind) noexcept {
    switch (kind) {
        case PackageExecutionKind::kPythonWorker:
            return "python_worker";
        case PackageExecutionKind::kNativeWorker:
            return "native_worker";
        case PackageExecutionKind::kGenericCli:
            return "generic_cli";
        case PackageExecutionKind::kBlueprintProgram:
            return "blueprint_program";
        case PackageExecutionKind::kUnknown:
            return "unknown";
    }
    return "unknown";
}

PackageExecutionKind package_execution_kind_from_string(std::string_view text) noexcept {
    if (text == "python_worker") return PackageExecutionKind::kPythonWorker;
    if (text == "native_worker") return PackageExecutionKind::kNativeWorker;
    if (text == "generic_cli") return PackageExecutionKind::kGenericCli;
    if (text == "blueprint_program") return PackageExecutionKind::kBlueprintProgram;
    return PackageExecutionKind::kUnknown;
}

std::string_view to_string(CompositePortDirection direction) noexcept {
    switch (direction) {
        case CompositePortDirection::kInput:
            return "input";
        case CompositePortDirection::kOutput:
            return "output";
        case CompositePortDirection::kUnknown:
            return "unknown";
    }
    return "unknown";
}

CompositePortDirection composite_port_direction_from_string(std::string_view text) noexcept {
    if (text == "input") return CompositePortDirection::kInput;
    if (text == "output") return CompositePortDirection::kOutput;
    return CompositePortDirection::kUnknown;
}

std::string_view to_string(CompositePortKind kind) noexcept {
    switch (kind) {
        case CompositePortKind::kData:
            return "data";
        case CompositePortKind::kExec:
            return "exec";
        case CompositePortKind::kEvent:
            return "event";
        case CompositePortKind::kUnknown:
            return "unknown";
    }
    return "unknown";
}

CompositePortKind composite_port_kind_from_string(std::string_view text) noexcept {
    if (text == "data") return CompositePortKind::kData;
    if (text == "exec") return CompositePortKind::kExec;
    if (text == "event") return CompositePortKind::kEvent;
    return CompositePortKind::kUnknown;
}

InterfaceBindBuilder interface_bind(std::string plugin_id, std::string name, std::string version) {
    return InterfaceBindBuilder(std::move(plugin_id), std::move(name), std::move(version));
}

}  // namespace openocean::plugin
