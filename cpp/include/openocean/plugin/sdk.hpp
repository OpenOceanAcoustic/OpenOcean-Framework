#pragma once

#include "editor_exporter.hpp"
#include "openocean/base/status.hpp"
#include "openocean/base/result.hpp"
#include "openocean/compiler/execution_plan.hpp"
#include "openocean/contracts/contract_validation.hpp"
#include "hot_reload.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace openocean::plugin {

inline constexpr std::string_view kArithmeticExamplePluginId =
    "openocean.example.arithmetic";
inline constexpr std::string_view kArithmeticExamplePluginVersion = "0.14.5";
inline constexpr std::string_view kArithmeticExampleNodeId =
    "Example.Arithmetic.Sum";
inline constexpr std::string_view kArithmeticRequestSchemaId =
    "example.arithmetic.sum_request.v1";
inline constexpr std::string_view kArithmeticResultSchemaId =
    "example.arithmetic.sum_result.v1";
inline constexpr std::string_view kArithmeticRequestTypeId =
    "example.arithmetic.SumRequest";
inline constexpr std::string_view kArithmeticResultTypeId =
    "example.arithmetic.SumResult";
inline constexpr std::string_view kArithmeticInputPinId = "input";
inline constexpr std::string_view kArithmeticOutputPinId = "output";

enum class PluginStubTarget {
    kUnknown = 0,
    kCppSdk,
    kPythonPydantic,
    kCommandExecutable,
};

[[nodiscard]] std::string_view to_string(PluginStubTarget target) noexcept;
[[nodiscard]] PluginStubTarget plugin_stub_target_from_string(
    std::string_view text) noexcept;

enum class SdkExecutorKind {
    kUnknown = 0,
    kInProcessCpp,
    kPythonPydantic,
    kCommandExecutable,
};

[[nodiscard]] std::string_view to_string(SdkExecutorKind kind) noexcept;
[[nodiscard]] SdkExecutorKind sdk_executor_kind_from_string(
    std::string_view text) noexcept;

enum class GeneratedFileKind {
    kUnknown = 0,
    kPackageMetadata,
    kManifestJson,
    kSchemaJson,
    kEditorJson,
    kCppStub,
    kPythonStub,
    kCommandStub,
    kSampleGraph,
    kSamplePayload,
    kDigestJson,
};

[[nodiscard]] std::string_view to_string(GeneratedFileKind kind) noexcept;

struct PluginStubDescriptor {
    PluginStubTarget target = PluginStubTarget::kUnknown;
    std::string name;
    std::string plugin_id;
    std::string plugin_version;
    std::string manifest_node_id;
    std::string schema_id;
    std::string schema_version;
    std::string entrypoint;
    std::string transport;
    std::string protocol;
    std::string body_json;
    std::vector<std::string> field_order;

    [[nodiscard]] bool operator==(const PluginStubDescriptor& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const PluginStubDescriptor& rhs) const noexcept {
        return !(*this == rhs);
    }
};

struct PluginStubPackage {
    std::vector<PluginStubDescriptor> descriptors;
    contracts::ContractValidationResult validation;

    [[nodiscard]] bool ok() const noexcept { return validation.ok(); }
};

struct GeneratedFile {
    GeneratedFileKind kind = GeneratedFileKind::kUnknown;
    std::filesystem::path relative_path;
    std::string content;

    [[nodiscard]] bool operator==(const GeneratedFile& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const GeneratedFile& rhs) const noexcept {
        return !(*this == rhs);
    }
};

struct ApkgBuildOptions {
    std::string package_name;
    bool include_samples = true;
};

struct ApkgPackage {
    std::filesystem::path package_root;
    PluginManifest manifest;
    std::vector<GeneratedFile> files;
    std::map<std::string, std::string> file_digests;
    std::string package_digest;
    contracts::ContractValidationResult validation;

    [[nodiscard]] bool ok() const noexcept { return validation.ok(); }
};

struct PluginInstallOptions {
    std::filesystem::path plugin_store_root;
    bool reject_existing = true;
    HotReloadManager* hot_reload = nullptr;
};

struct InstalledPluginPackage {
    std::filesystem::path install_root;
    PluginManifest manifest;
    std::string package_digest;
    std::uint64_t generation = 0;
};

struct PluginSdkPackage;

class SdkPayloadBuilder {
public:
    SdkPayloadBuilder(std::string schema_id, std::string schema_version);

    SdkPayloadBuilder& description(std::string value);
    SdkPayloadBuilder& field(EditorFieldSpec spec);
    SdkPayloadBuilder& field(std::string id,
                             contracts::PayloadValueType type,
                             bool required,
                             std::size_t display_order);

    [[nodiscard]] EditorPayloadSpec build() const;

private:
    EditorPayloadSpec spec_;
};

class SdkNodeBuilder {
public:
    SdkNodeBuilder(std::string id, std::string display_name);

    SdkNodeBuilder& domain_role(core::DomainRole role);
    SdkNodeBuilder& parameter_schema(std::string schema_id);
    SdkNodeBuilder& input_schema(std::string schema_id);
    SdkNodeBuilder& output_schema(std::string schema_id);
    SdkNodeBuilder& input_mode(InputMode mode);
    SdkNodeBuilder& streaming_mode(StreamingMode mode);
    SdkNodeBuilder& provided_capabilities(core::Capability capabilities);
    SdkNodeBuilder& required_capabilities(core::Capability capabilities);
    SdkNodeBuilder& physical_assumption(PhysicalAssumption assumption);

    [[nodiscard]] EditorNodeSpec build() const;

private:
    EditorNodeSpec spec_;
};

class PluginSdkBuilder {
public:
    PluginSdkBuilder(std::string plugin_id,
                     std::string name,
                     std::string version);

    PluginSdkBuilder& abi_version(std::string value);
    PluginSdkBuilder& runtime_requirement(RuntimeRequirement requirement);
    PluginSdkBuilder& payload(EditorPayloadSpec payload);
    PluginSdkBuilder& node(EditorNodeSpec node);

    [[nodiscard]] EditorPluginSpec build() const;

private:
    EditorPluginSpec spec_;
};

class InterfaceBindBuilder {
public:
    InterfaceBindBuilder(std::string plugin_id,
                         std::string name,
                         std::string version);

    InterfaceBindBuilder& abi_version(std::string value);
    InterfaceBindBuilder& runtime_requirement(RuntimeRequirement requirement);
    InterfaceBindBuilder& payload(EditorPayloadSpec payload);
    InterfaceBindBuilder& node(EditorNodeSpec node);
    InterfaceBindBuilder& executor_kind(SdkExecutorKind kind);
    InterfaceBindBuilder& command_entrypoint(std::string value);

    [[nodiscard]] EditorPluginSpec build_spec() const;
    [[nodiscard]] PluginSdkPackage build_package() const;

private:
    EditorPluginSpec spec_;
    SdkExecutorKind executor_kind_ = SdkExecutorKind::kInProcessCpp;
    std::string command_entrypoint_ = "${OPENOCEAN_PLUGIN_EXECUTABLE}";
};

struct PluginSdkPackage {
    EditorPluginSpec spec;
    EditorExportResult export_result;
    PluginStubPackage stubs;

    [[nodiscard]] bool ok() const noexcept {
        return export_result.ok() && stubs.ok();
    }
    [[nodiscard]] const PluginManifest& manifest() const noexcept {
        return export_result.manifest;
    }
};

[[nodiscard]] contracts::ContractValidationResult validate_stub_package(
    const PluginStubPackage& package);
[[nodiscard]] contracts::ContractValidationResult validate_generated_files(
    const std::vector<GeneratedFile>& files);

[[nodiscard]] PluginStubDescriptor build_cpp_sdk_stub_descriptor(
    const EditorPluginSpec& spec);
[[nodiscard]] PluginStubDescriptor build_python_pydantic_stub_descriptor(
    const EditorPluginSpec& plugin,
    const EditorPayloadSpec& payload,
    std::string class_name);
[[nodiscard]] PluginStubDescriptor build_command_executable_stub_descriptor(
    const EditorPluginSpec& plugin,
    const EditorNodeSpec& node,
    std::string executable_token);

[[nodiscard]] InterfaceBindBuilder interface_bind(std::string plugin_id,
                                                  std::string name,
                                                  std::string version);
[[nodiscard]] PluginSdkPackage build_sdk_package_from_spec(
    const EditorPluginSpec& spec,
    SdkExecutorKind executor_kind = SdkExecutorKind::kInProcessCpp,
    std::string command_entrypoint = "${OPENOCEAN_PLUGIN_EXECUTABLE}");
[[nodiscard]] std::vector<GeneratedFile> generate_sdk_files(
    const PluginSdkPackage& package,
    const ApkgBuildOptions& options = {});
[[nodiscard]] Result<ApkgPackage> build_apkg_package(
    const PluginSdkPackage& package,
    const std::filesystem::path& package_root,
    const ApkgBuildOptions& options = {});
[[nodiscard]] Result<ApkgPackage> inspect_apkg_package(
    const std::filesystem::path& package_root);
[[nodiscard]] Result<InstalledPluginPackage> install_apkg_package(
    const std::filesystem::path& package_root,
    const PluginInstallOptions& options);

[[nodiscard]] PluginSdkPackage build_arithmetic_example_plugin_package();
[[nodiscard]] compiler::ExecutionPlan arithmetic_example_execution_plan(
    std::string node_id = "arithmetic_sum");
[[nodiscard]] runtime::RunContext::DataPayload arithmetic_example_input_payload(
    double lhs,
    double rhs);
[[nodiscard]] Status install_arithmetic_example_executor(
    runtime::NodeExecutorRegistry& registry);

}  // namespace openocean::plugin
