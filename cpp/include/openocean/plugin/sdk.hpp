#include "openocean/io/json.hpp"
#pragma once

#include "editor_exporter.hpp"
#include "hot_reload.hpp"
#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
#include "openocean/compiler/execution_plan.hpp"
#include "openocean/contracts/contract_validation.hpp"
#include "openocean/contracts/domain_contract.hpp"
#include "openocean/plugin/typed_port.hpp"
namespace openocean::runtime {
class NodeExecutorRegistry;
}

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "openocean/wire/stable_abi.hpp"

namespace openocean::plugin {

// Registration identifies the public contract independently of the host type name.
template <class T>
struct ContractTraits;

inline constexpr std::string_view kArithmeticExamplePluginId = "openocean.example.arithmetic";
inline constexpr std::string_view kArithmeticExamplePluginVersion = "0.14.5";
inline constexpr std::string_view kArithmeticExampleNodeId = "Example.Arithmetic.Sum";
inline constexpr std::string_view kArithmeticRequestSchemaId = "example.arithmetic.sum_request.v1";
inline constexpr std::string_view kArithmeticResultSchemaId = "example.arithmetic.sum_result.v1";
inline constexpr std::string_view kArithmeticRequestTypeId = "example.arithmetic.SumRequest";
inline constexpr std::string_view kArithmeticResultTypeId = "example.arithmetic.SumResult";
inline constexpr std::string_view kArithmeticInputPinId = "input";
inline constexpr std::string_view kArithmeticOutputPinId = "output";

inline constexpr std::string_view kCoreChainPluginId = "openocean.example.core_chain";
inline constexpr std::string_view kCoreChainPluginVersion = "1.0.0";
inline constexpr std::string_view kCoreChainNodeId = "Example.CoreChain.Sum";
inline constexpr std::string_view kCoreChainRequestSchemaId = "openocean.core_chain.sum_request.v1";
inline constexpr std::string_view kCoreChainResultSchemaId = "openocean.core_chain.sum_result.v1";
inline constexpr std::string_view kCoreChainRequestTypeId = "openocean.core_chain.SumRequest";
inline constexpr std::string_view kCoreChainResultTypeId = "openocean.core_chain.SumResult";

inline constexpr std::string_view kCertificationFaultFixtureFormat =
    "openocean.apkg.certification_fault_fixture";
inline constexpr std::uint32_t kCertificationFaultFixtureVersion = 1;
inline constexpr std::string_view kCertificationFaultFixturePath =
    "certification/fault_fixture.json";

enum class PluginStubTarget {
    kUnknown = 0,
    kCppSdk,
    kPythonPydantic,
    kCommandExecutable,
    kProcessWorker,
};

[[nodiscard]] std::string_view to_string(PluginStubTarget target) noexcept;
[[nodiscard]] PluginStubTarget plugin_stub_target_from_string(std::string_view text) noexcept;

enum class SdkExecutorKind {
    kUnknown = 0,
    kInProcessCpp,
    kPythonPydantic,
    kCommandExecutable,
    kProcessWorker,
    kBlueprintProgram,
};

[[nodiscard]] std::string_view to_string(SdkExecutorKind kind) noexcept;
[[nodiscard]] SdkExecutorKind sdk_executor_kind_from_string(std::string_view text) noexcept;

enum class GeneratedFileKind {
    kUnknown = 0,
    kPackageMetadata,
    kPackageSpec,
    kManifestJson,
    kSchemaJson,
    kInterfaceJson,
    kEditorJson,
    kEditorYaml,
    kCppStub,
    kPythonStub,
    kCommandStub,
    kProcessWorkerStub,
    kRuntimeBinary,
    kSampleGraph,
    kSamplePayload,
    kDeveloperLog,
    kLicense,
    kDigestJson,
    kBlueprintAsset,
    kDependencyLock,
    kBundledPackage,
};

enum class PluginNodeRole : std::uint8_t {
    kUnknown = 0,
    kAlgorithm,
    kAdapter,
    kSource,
    kSink,
    kVisualization,
};

enum class PluginNodeActivationMode : std::uint8_t {
    kUnknown = 0,
    kExecAction,
    kPureData,
};

enum class PackageExecutionKind : std::uint8_t {
    kUnknown = 0,
    kNativeWorker,
    kGenericCli,
    kBlueprintProgram,
    kPythonWorker,
};

enum class CompositePortDirection : std::uint8_t {
    kUnknown = 0,
    kInput,
    kOutput,
};

enum class CompositePortKind : std::uint8_t {
    kUnknown = 0,
    kData,
    kExec,
    kEvent,
};

struct AdapterContract {
    std::string source_schema_id;
    std::string target_schema_id;
    bool lossless = false;
    bool deterministic = true;
    bool stateful = false;
    bool streaming = false;
};

struct PluginExecOutcomeContract {
    std::string outcome_id;
    std::string display_name;
    blueprint::ExecOutcomeClass outcome_class = blueprint::ExecOutcomeClass::kNone;
    bool terminal_allowed = false;

    [[nodiscard]] bool operator==(const PluginExecOutcomeContract&) const = default;
};

struct PackageNodeContract {
    std::string node_id;
    PluginNodeRole role = PluginNodeRole::kUnknown;
    std::optional<AdapterContract> adapter;
    PluginNodeActivationMode activation_mode = PluginNodeActivationMode::kExecAction;
    std::vector<PluginExecOutcomeContract> exec_outcomes{
        {"done", "Done", blueprint::ExecOutcomeClass::kSuccess, true},
        {"failed", "Failed", blueprint::ExecOutcomeClass::kFailure, false},
    };
};

struct GenericCliMapping {
    std::vector<std::string> argv_template;
    bool stdin_json = false;
    bool stdout_json = false;
    std::string input_artifact_field;
    std::string output_file_field;
    std::string wrapper_script;
};

struct CompositePublicPortBinding {
    std::string public_pin_id;
    CompositePortDirection direction = CompositePortDirection::kUnknown;
    CompositePortKind kind = CompositePortKind::kUnknown;
    std::string schema_id;
    std::string type_id;
    std::string internal_asset_id;
    std::string internal_node_id;
    std::string internal_pin_id;
    std::string field_path;  // Legacy dot-path input.
    std::optional<core::FieldPath> path{};

    [[nodiscard]] bool operator==(const CompositePublicPortBinding&) const = default;
};

struct PluginDependencySpec {
    std::string plugin_id;
    std::string version;
    std::string package_digest;
    std::string interface_hash;

    [[nodiscard]] bool operator==(const PluginDependencySpec&) const = default;
};

struct CompositeAssetSpec {
    std::string asset_path;
    std::string asset_id;
    std::string asset_type;
    std::string content_digest;
    std::string execution_digest;

    [[nodiscard]] bool operator==(const CompositeAssetSpec&) const = default;
};

struct CompositeProgramSpec {
    std::string root_asset_path;
    std::string root_asset_id;
    std::string content_digest;
    std::string execution_digest;
    std::uint32_t max_call_depth = 64;
    std::vector<CompositeAssetSpec> assets;
    std::vector<CompositePublicPortBinding> public_bindings;
    std::vector<PluginDependencySpec> dependencies;

    [[nodiscard]] bool operator==(const CompositeProgramSpec&) const = default;
};

struct PackageRuntimeFile {
    std::filesystem::path source_path;
    std::string relative_path;
    std::string digest;
    [[nodiscard]] bool operator==(const PackageRuntimeFile&) const = default;
};

struct PackageExecutionSpec {
    PackageExecutionKind kind = PackageExecutionKind::kUnknown;
    std::string entrypoint;
    std::filesystem::path source_executable;
    std::vector<PackageRuntimeFile> runtime_files;
    GenericCliMapping cli;
    std::uint64_t timeout_ms = 30000;
    std::size_t max_stdout_bytes = 1024U * 1024U;
    std::size_t max_stderr_bytes = 256U * 1024U;
    std::optional<CompositeProgramSpec> composite;
};

struct PluginPackageSpec;

[[nodiscard]] std::string_view to_string(GeneratedFileKind kind) noexcept;

enum class CertificationFaultKind : std::uint8_t {
    kUnknown = 0,
    kWorkerCrash,
    kRunTimeout,
    kMalformedJson,
    kRequestIdMismatch,
    kOutputLimit,
};

[[nodiscard]] std::string_view to_string(CertificationFaultKind kind) noexcept;
[[nodiscard]] CertificationFaultKind certification_fault_kind_from_string(
    std::string_view text) noexcept;

struct CertificationFaultCase {
    std::string id;
    CertificationFaultKind kind = CertificationFaultKind::kUnknown;
    std::string payload_json;  // Legacy text input.
    std::uint64_t timeout_ms = 1000;
    std::size_t max_message_bytes = 1024U * 1024U;
    std::optional<nlohmann::ordered_json> payload{};
    [[nodiscard]] Result<nlohmann::ordered_json> resolved_payload() const;
};

struct CertificationFaultFixture {
    std::string format = std::string(kCertificationFaultFixtureFormat);
    std::uint32_t format_version = kCertificationFaultFixtureVersion;
    std::string healthy_payload_json;  // Legacy text input.
    std::vector<CertificationFaultCase> cases;
    std::optional<nlohmann::ordered_json> healthy_payload{};
    [[nodiscard]] Result<nlohmann::ordered_json> resolved_healthy_payload() const;
};

[[nodiscard]] contracts::ContractValidationResult validate_certification_fault_fixture(
    const CertificationFaultFixture& fixture);
[[nodiscard]] nlohmann::ordered_json certification_fault_fixture_to_json(
    const CertificationFaultFixture& fixture);
[[nodiscard]] Result<CertificationFaultFixture> certification_fault_fixture_from_json(
    std::string_view text);
[[nodiscard]] Result<CertificationFaultFixture> certification_fault_fixture_from_json_object(
    const nlohmann::ordered_json& value);

enum class SdkLogLevel {
    kUnknown = 0,
    kTrace,
    kDebug,
    kInfo,
    kWarning,
    kError,
};

[[nodiscard]] std::string_view to_string(SdkLogLevel level) noexcept;
[[nodiscard]] SdkLogLevel sdk_log_level_from_string(std::string_view text) noexcept;

struct SdkLogOptions {
    bool enabled = false;
    SdkLogLevel minimum_level = SdkLogLevel::kInfo;
    bool capture_stdout = false;
    bool capture_stderr = true;
    bool include_payload_summary = true;
    bool include_artifact_summary = true;
    std::uint64_t max_bytes_per_run = 64U * 1024U;
    std::filesystem::path relative_log_path = std::filesystem::path("logs") / "openocean_sdk.log";
    std::map<std::string, std::string> attributes;

    [[nodiscard]] bool operator==(const SdkLogOptions& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const SdkLogOptions& rhs) const noexcept {
        return !(*this == rhs);
    }
};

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
    bool requires_shared_artifacts = false;
    std::optional<nlohmann::ordered_json> body{};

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
    std::vector<GeneratedFile> additional_files;
};

struct CompositeApkgBuildOptions {
    std::filesystem::path authoring_root;
    std::filesystem::path dependency_store_root;
    bool bundle_dependencies = false;
    std::uint32_t max_dependency_depth = 16;
    std::size_t max_package_count = 256;
    std::uint64_t max_total_uncompressed_bytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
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

enum class PluginInstallMode {
    kRejectExisting = 0,
    kEnsureExisting,
    kReplaceExisting,
};

struct PluginInstallOptions {
    std::filesystem::path plugin_store_root;
    PluginInstallMode mode = PluginInstallMode::kRejectExisting;
    HotReloadManager* hot_reload = nullptr;
};

struct InstalledPluginPackage {
    std::filesystem::path install_root;
    PluginManifest manifest;
    std::string package_digest;
    std::uint64_t generation = 0;
    bool already_installed = false;
};

struct RemovedPluginPackage {
    std::string plugin_id;
    std::string plugin_version;
    std::filesystem::path former_install_root;
    std::uint64_t generation = 0;
};

struct PluginSdkPackage;

struct SdkCodecFieldOptions {
    bool required = true;
    std::string display_name;
    std::string description;
    std::string unit;
    std::vector<int> shape;
    std::vector<std::string> semantic_tags;
    EditorFieldImportance importance = EditorFieldImportance::kNormal;
    EditorGroupExpansion expansion = EditorGroupExpansion::kAuto;
    std::string widget;
    std::vector<std::string> enum_values;
    bool connectable = true;
};

namespace detail {

template <class T>
struct IsOptional : std::false_type {};

template <class T>
struct IsOptional<std::optional<T>> : std::true_type {
    using value_type = T;
};

template <class T>
inline constexpr bool kIsOptional = IsOptional<std::decay_t<T>>::value;

template <class T>
struct OptionalValue {
    using type = std::decay_t<T>;
};

template <class T>
struct OptionalValue<std::optional<T>> {
    using type = T;
};

template <class T>
using OptionalValueT = typename OptionalValue<std::decay_t<T>>::type;

template <class T>
struct IsVector : std::false_type {};

template <class T, class Alloc>
struct IsVector<std::vector<T, Alloc>> : std::true_type {
    using value_type = T;
};

template <class T>
inline constexpr bool kIsVector = IsVector<std::decay_t<T>>::value;

template <class T>
struct VectorValue {
    using type = void;
};

template <class T, class Alloc>
struct VectorValue<std::vector<T, Alloc>> {
    using type = T;
};

template <class T>
using VectorValueT = typename VectorValue<std::decay_t<T>>::type;

template <class T>
struct IsStringLike : std::bool_constant<std::is_same_v<std::decay_t<T>, std::string> ||
                                         std::is_same_v<std::decay_t<T>, std::string_view> ||
                                         std::is_same_v<std::decay_t<T>, const char*> ||
                                         std::is_same_v<std::decay_t<T>, char*>> {};

template <class T>
struct IsJsonLike : std::bool_constant<std::is_same_v<std::decay_t<T>, nlohmann::json> ||
                                       std::is_same_v<std::decay_t<T>, nlohmann::ordered_json>> {};

template <class T>
struct IsArtifactDescriptor : std::is_same<std::decay_t<T>, artifact::ArtifactDescriptor> {};

template <class T>
[[nodiscard]] constexpr contracts::PayloadValueType codec_value_type() noexcept {
    using U = OptionalValueT<T>;
    if constexpr (IsStringLike<U>::value) {
        return contracts::PayloadValueType::kString;
    } else if constexpr (std::is_same_v<std::decay_t<U>, bool>) {
        return contracts::PayloadValueType::kBool;
    } else if constexpr (std::is_integral_v<std::decay_t<U>> &&
                         !std::is_same_v<std::decay_t<U>, bool>) {
        return contracts::PayloadValueType::kInt64;
    } else if constexpr (std::is_floating_point_v<std::decay_t<U>>) {
        return contracts::PayloadValueType::kFloat64;
    } else if constexpr (kIsVector<U> && std::is_floating_point_v<std::decay_t<VectorValueT<U>>>) {
        return contracts::PayloadValueType::kArrayFloat64;
    } else if constexpr (IsArtifactDescriptor<U>::value) {
        return contracts::PayloadValueType::kArtifactRef;
    } else {
        return contracts::PayloadValueType::kJson;
    }
}

class SdkSchemaArchive {
public:
    SdkSchemaArchive(std::string schema_id, std::string schema_version,
                     std::string description = {}, bool capture_defaults = false)
        : schema_id_(std::move(schema_id)),
          schema_version_(std::move(schema_version)),
          description_(std::move(description)),
          capture_defaults_(capture_defaults) {}

    template <class T>
    void field(std::string id, T& value, const SdkCodecFieldOptions& options = {}) {
        using U = OptionalValueT<T>;
        if constexpr (!IsJsonLike<U>::value && !IsArtifactDescriptor<U>::value && !kIsVector<U> &&
                      requires(SdkSchemaArchive& archive, U& nested) {
                          openocean_codec(archive, nested);
                      }) {
            const auto path = qualified_path(id);
            EditorFieldGroupSpec group;
            group.path = path;
            group.parent_path = prefix_;
            group.display_name =
                options.display_name.empty() ? id : std::move(options.display_name);
            group.display_order = next_group_order_++;
            group.importance = options.importance;
            group.expansion = options.expansion;
            group.description = std::move(options.description);
            groups_.push_back(std::move(group));

            const auto previous_prefix = prefix_;
            prefix_ = path;
            if constexpr (kIsOptional<T>) {
                U empty{};
                if (value.has_value()) {
                    openocean_codec(*this, *value);
                } else {
                    openocean_codec(*this, empty);
                }
            } else {
                openocean_codec(*this, value);
            }
            prefix_ = previous_prefix;
            return;
        }

        EditorFieldSpec spec;
        spec.id = qualified_path(id);
        spec.parent_path = prefix_;
        spec.display_name =
            options.display_name.empty() ? std::move(id) : std::move(options.display_name);
        spec.type = codec_value_type<T>();
        spec.required = !kIsOptional<T> && options.required;
        spec.description = std::move(options.description);
        spec.unit = std::move(options.unit);
        spec.shape = std::move(options.shape);
        spec.semantic_tags = std::move(options.semantic_tags);
        spec.importance = options.importance;
        spec.visibility = options.importance == EditorFieldImportance::kCritical
                              ? "primary"
                              : std::string(to_string(options.importance));
        spec.widget = std::move(options.widget);
        spec.enum_values = std::move(options.enum_values);
        spec.connectable = options.connectable;
        if (capture_defaults_) {
            if constexpr (kIsOptional<T>) {
                if (value.has_value()) spec.default_value_object = default_json(*value);
            } else if constexpr (!IsArtifactDescriptor<T>::value) {
                spec.default_value_object = default_json(value);
            }
        }
        spec.display_order = next_order_++;
        fields_.push_back(std::move(spec));
    }

    [[nodiscard]] EditorPayloadSpec build() const {
        EditorPayloadSpec spec;
        spec.schema_id = schema_id_;
        spec.schema_version = schema_version_;
        spec.description = description_;
        spec.fields = fields_;
        spec.groups = groups_;
        return spec;
    }

private:
    template <class T>
    [[nodiscard]] static nlohmann::ordered_json default_json(const T& value) {
        using U = std::decay_t<T>;
        if constexpr (IsStringLike<U>::value) {
            return std::string(value);
        } else if constexpr (std::is_same_v<U, bool>) {
            return value;
        } else if constexpr (std::is_integral_v<U> && !std::is_same_v<U, bool>) {
            if constexpr (std::is_unsigned_v<U>)
                return static_cast<std::uint64_t>(value);
            else
                return static_cast<std::int64_t>(value);
        } else if constexpr (std::is_floating_point_v<U>) {
            return static_cast<double>(value);
        } else if constexpr (kIsVector<U>) {
            nlohmann::ordered_json array = nlohmann::ordered_json::array();
            std::transform(value.begin(), value.end(), std::back_inserter(array),
                           [](const auto& item) { return default_json(item); });
            return array;
        } else if constexpr (IsJsonLike<U>::value) {
            return value;
        } else {
            return nullptr;
        }
    }

    [[nodiscard]] std::string qualified_path(std::string_view id) const {
        return prefix_.empty() ? std::string(id) : prefix_ + "." + std::string(id);
    }

    std::string schema_id_;
    std::string schema_version_;
    std::string description_;
    std::size_t next_order_ = 1;
    std::size_t next_group_order_ = 1;
    std::string prefix_;
    bool capture_defaults_ = false;
    std::vector<EditorFieldSpec> fields_;
    std::vector<EditorFieldGroupSpec> groups_;
};

class SdkJsonArchive {
public:
    template <class T>
    void field(std::string id, const T& value, const SdkCodecFieldOptions& options = {}) {
        (void)options;
        json_[std::move(id)] = to_json_value(value);
    }

    [[nodiscard]] const nlohmann::ordered_json& json() const noexcept { return json_; }
    [[nodiscard]] std::string dump() const { return json_.dump(); }

private:
    template <class T>
    [[nodiscard]] static nlohmann::ordered_json object_to_json(const T& value) {
        auto copy = value;
        SdkJsonArchive nested;
        openocean_codec(nested, copy);
        return nested.json();
    }

    template <class T>
    [[nodiscard]] static nlohmann::ordered_json to_json_value(const T& value) {
        using U = std::decay_t<T>;
        if constexpr (kIsOptional<U>) {
            if (!value.has_value()) return nullptr;
            return to_json_value(*value);
        } else if constexpr (IsStringLike<U>::value) {
            return std::string(value);
        } else if constexpr (std::is_same_v<U, bool>) {
            return value;
        } else if constexpr (std::is_integral_v<U> && !std::is_same_v<U, bool>) {
            if constexpr (std::is_unsigned_v<U>)
                return static_cast<std::uint64_t>(value);
            else
                return static_cast<std::int64_t>(value);
        } else if constexpr (std::is_floating_point_v<U>) {
            return static_cast<double>(value);
        } else if constexpr (kIsVector<U>) {
            nlohmann::ordered_json array = nlohmann::ordered_json::array();
            std::transform(value.begin(), value.end(), std::back_inserter(array),
                           [](const auto& item) { return to_json_value(item); });
            return array;
        } else if constexpr (IsJsonLike<U>::value) {
            return value;
        } else if constexpr (IsArtifactDescriptor<U>::value) {
            return nlohmann::ordered_json(artifact::artifact_descriptor_to_json_object(value));
        } else {
            return object_to_json(value);
        }
    }

    nlohmann::ordered_json json_ = nlohmann::ordered_json::object();
};

class SdkJsonReadArchive {
public:
    explicit SdkJsonReadArchive(const nlohmann::ordered_json& json, std::string prefix = {})
        : json_(json), prefix_(std::move(prefix)) {
        if (!json_.is_object()) {
            status_ =
                read_error(ErrorCode::kTypeMismatch, "typed payload value must be a JSON object",
                           prefix_.empty() ? "payload" : prefix_);
        }
    }

    template <class T>
    void field(std::string id, T& value, const SdkCodecFieldOptions& options = {}) {
        if (!status_.ok()) return;
        const auto path = qualified_path(id);
        const auto it = json_.find(id);
        if (it == json_.end() || it->is_null()) {
            if constexpr (kIsOptional<T>) {
                value.reset();
                return;
            }
            if (!options.required) return;
            status_ = read_error(ErrorCode::kFieldMissing, "typed payload field is missing", path);
            return;
        }
        assign_json_value(*it, value, path);
    }

    [[nodiscard]] const Status& status() const noexcept { return status_; }

private:
    [[nodiscard]] static Status read_error(ErrorCode code, std::string message, std::string path) {
        return Status::Error(code, std::move(message), "plugin.sdk.typed_payload", {}, {},
                             std::move(path),
                             "Pass a JSON value matching the generated plugin schema.");
    }

    [[nodiscard]] std::string qualified_path(std::string_view id) const {
        return prefix_.empty() ? std::string(id) : prefix_ + "." + std::string(id);
    }

    template <class T>
    void assign_json_value(const nlohmann::ordered_json& json, T& value, const std::string& path) {
        using U = std::decay_t<T>;
        if constexpr (kIsOptional<U>) {
            typename IsOptional<U>::value_type decoded{};
            assign_json_value(json, decoded, path);
            if (status_.ok()) value = std::move(decoded);
        } else if constexpr (std::is_same_v<U, std::string>) {
            if (!json.is_string()) return set_type_error(path, "string");
            value = json.template get<std::string>();
        } else if constexpr (IsStringLike<U>::value) {
            static_assert(std::is_same_v<U, std::string>,
                          "typed payload string fields must own their storage; use std::string");
        } else if constexpr (std::is_same_v<U, bool>) {
            if (!json.is_boolean()) return set_type_error(path, "boolean");
            value = json.template get<bool>();
        } else if constexpr (std::is_integral_v<U> && !std::is_same_v<U, bool>) {
            if (!json.is_number_integer() && !json.is_number_unsigned()) {
                return set_type_error(path, "integer");
            }
            if constexpr (std::is_signed_v<U>) {
                if (json.is_number_unsigned()) {
                    const auto decoded = json.template get<std::uint64_t>();
                    if (decoded > static_cast<std::uint64_t>(std::numeric_limits<U>::max())) {
                        status_ = read_error(ErrorCode::kInvalidArgument,
                                             "typed payload integer is out of range", path);
                        return;
                    }
                    value = static_cast<U>(decoded);
                    return;
                }
                const auto decoded = json.template get<std::int64_t>();
                if (decoded < static_cast<std::int64_t>(std::numeric_limits<U>::min()) ||
                    decoded > static_cast<std::int64_t>(std::numeric_limits<U>::max())) {
                    status_ = read_error(ErrorCode::kInvalidArgument,
                                         "typed payload integer is out of range", path);
                    return;
                }
                value = static_cast<U>(decoded);
            } else {
                if (!json.is_number_unsigned() && json.template get<std::int64_t>() < 0) {
                    status_ = read_error(ErrorCode::kInvalidArgument,
                                         "typed payload unsigned integer is negative", path);
                    return;
                }
                const auto decoded =
                    json.is_number_unsigned()
                        ? json.template get<std::uint64_t>()
                        : static_cast<std::uint64_t>(json.template get<std::int64_t>());
                if (decoded > static_cast<std::uint64_t>(std::numeric_limits<U>::max())) {
                    status_ = read_error(ErrorCode::kInvalidArgument,
                                         "typed payload integer is out of range", path);
                    return;
                }
                value = static_cast<U>(decoded);
            }
        } else if constexpr (std::is_floating_point_v<U>) {
            if (!json.is_number()) return set_type_error(path, "number");
            const auto decoded = json.template get<double>();
            if (!std::isfinite(decoded)) {
                status_ = read_error(ErrorCode::kInvalidArgument,
                                     "typed payload number must be finite", path);
                return;
            }
            if (decoded > static_cast<double>(std::numeric_limits<U>::max()) ||
                decoded < -static_cast<double>(std::numeric_limits<U>::max())) {
                status_ = read_error(ErrorCode::kInvalidArgument,
                                     "typed floating point value is out of range", path);
                return;
            }
            value = static_cast<U>(decoded);
        } else if constexpr (kIsVector<U>) {
            if (!json.is_array()) return set_type_error(path, "array");
            value.clear();
            value.reserve(json.size());
            std::size_t index = 0;
            for (const auto& item : json) {
                VectorValueT<U> decoded{};
                assign_json_value(item, decoded, path + "[" + std::to_string(index) + "]");
                if (!status_.ok()) return;
                value.push_back(std::move(decoded));
                ++index;
            }
        } else if constexpr (IsJsonLike<U>::value) {
            value = json;
        } else if constexpr (IsArtifactDescriptor<U>::value) {
            auto decoded = artifact::artifact_descriptor_from_json_object(json);
            if (decoded.is_error()) {
                status_ = decoded.status();
                return;
            }
            value = std::move(decoded).value();
        } else if constexpr (requires(SdkJsonReadArchive& archive, U& nested) {
                                 openocean_codec(archive, nested);
                             }) {
            if (!json.is_object()) return set_type_error(path, "object");
            SdkJsonReadArchive nested(json, path);
            openocean_codec(nested, value);
            if (!nested.status().ok()) status_ = nested.status();
        } else {
            static_assert(sizeof(U) == 0, "typed payload field type has no OpenOcean ADL codec");
        }
    }

    void set_type_error(const std::string& path, std::string_view expected) {
        status_ = read_error(ErrorCode::kTypeMismatch,
                             "typed payload field must be " + std::string(expected), path);
    }

    const nlohmann::ordered_json& json_;
    std::string prefix_;
    Status status_ = Status::Ok();
};

}  // namespace detail

template <class T>
[[nodiscard]] EditorPayloadSpec typed_payload(std::string schema_id, std::string schema_version,
                                              std::string description = {}) {
    static_assert(std::is_default_constructible_v<T>,
                  "OpenOcean typed_payload<T> v1 requires a default-constructible T so schema "
                  "generation can call openocean_codec without a live plugin object.");
    T value{};
    detail::SdkSchemaArchive archive(std::move(schema_id), std::move(schema_version),
                                     std::move(description));
    openocean_codec(archive, value);
    return archive.build();
}

template <class T>
[[nodiscard]] EditorPayloadSpec typed_payload_from_value(T value, std::string schema_id,
                                                         std::string schema_version,
                                                         std::string description = {}) {
    detail::SdkSchemaArchive archive(std::move(schema_id), std::move(schema_version),
                                     std::move(description), true);
    openocean_codec(archive, value);
    return archive.build();
}

template <class T>
[[nodiscard]] nlohmann::ordered_json typed_payload_to_json(const T& value) {
    detail::SdkJsonArchive archive;
    archive.field("payload", value);
    auto root = archive.json();
    auto checked = io::validate_json(nlohmann::json(root));
    if (!checked.ok()) throw std::invalid_argument(checked.message());
    if constexpr (requires { ContractTraits<T>::schema(); }) {
        const auto schema = ContractTraits<T>::schema();
        if (!schema.contract_package_closure.empty()) {
            auto registry = contracts::DomainContractRegistry::from_descriptors(
                schema.contract_package_closure);
            if (!registry.ok()) throw std::invalid_argument(registry.status().message());
            auto status = registry.value().validate_value(schema.schema_id, schema.schema_version,
                                                          root.at("payload"));
            if (!status.ok())
                throw std::invalid_argument(status.field_path() + ": " + status.message());
        }
    }
    return root.at("payload");
}

template <class T>
[[nodiscard]] Result<T> typed_payload_from_json_object(const nlohmann::ordered_json& json) {
    auto checked = io::validate_json(nlohmann::json(json));
    if (!checked.ok()) return Result<T>::Error(checked);
    if (!json.is_object())
        return Result<T>::Error(ErrorCode::kTypeMismatch, "typed payload must be an object");
    if constexpr (requires { ContractTraits<T>::schema(); }) {
        const auto schema = ContractTraits<T>::schema();
        if (!schema.contract_package_closure.empty()) {
            auto registry = contracts::DomainContractRegistry::from_descriptors(
                schema.contract_package_closure);
            if (!registry.ok()) return Result<T>::Error(registry.status());
            auto status =
                registry.value().validate_value(schema.schema_id, schema.schema_version, json);
            if (!status.ok()) return Result<T>::Error(status);
        }
    }
    T value{};
    detail::SdkJsonReadArchive archive(json);
    openocean_codec(archive, value);
    if (!archive.status().ok()) return Result<T>::Error(archive.status());
    return Result<T>::Ok(std::move(value));
}
template <class T>
[[nodiscard]] Result<T> typed_payload_from_json(std::string_view text) {
    auto parsed = io::parse_json(text);
    if (!parsed.ok()) return Result<T>::Error(parsed.status());
    return typed_payload_from_json_object<T>(nlohmann::ordered_json(parsed.value()));
}

template <class T>
[[nodiscard]] Result<wire::PayloadEnvelope> make_typed_payload_envelope(
    const contracts::PayloadSchema& schema, std::string message_name, const T& value,
    const wire::BinaryCodecLimits& limits = {}) {
    if constexpr (requires { ContractTraits<T>::schema(); }) {
        const auto declared = ContractTraits<T>::schema();
        if (declared.schema_id != schema.schema_id ||
            declared.schema_version != schema.schema_version ||
            declared.contract_package_closure != schema.contract_package_closure)
            return Result<wire::PayloadEnvelope>::Error(
                ErrorCode::kSchemaViolation,
                "typed contract cannot be encoded with a different or downgraded schema");
    }
    detail::SdkJsonArchive archive;
    auto copy = value;
    openocean_codec(archive, copy);
    return wire::make_inline_payload_envelope_object(schema, std::move(message_name),
                                                     archive.json(), limits);
}

[[nodiscard]] EditorPayloadSpec opaque_json_payload(std::string schema_id,
                                                    std::string schema_version,
                                                    std::string field_id = "payload",
                                                    std::string description = {});
[[nodiscard]] EditorPayloadSpec artifact_payload(std::string schema_id, std::string schema_version,
                                                 std::string field_id = "artifact",
                                                 std::string description = {});

class SdkPayloadBuilder {
public:
    SdkPayloadBuilder(std::string schema_id, std::string schema_version);

    SdkPayloadBuilder& description(std::string value);
    SdkPayloadBuilder& field(EditorFieldSpec spec);
    SdkPayloadBuilder& field(std::string id, contracts::PayloadValueType type, bool required,
                             std::size_t display_order);

    [[nodiscard]] EditorPayloadSpec build() const;

private:
    EditorPayloadSpec spec_;
};

class SdkNodeBuilder {
public:
    SdkNodeBuilder(std::string id, std::string display_name);

    SdkNodeBuilder& parameter_schema(std::string schema_id);
    SdkNodeBuilder& input_schema(std::string schema_id);
    SdkNodeBuilder& output_schema(std::string schema_id);
    SdkNodeBuilder& input_mode(InputMode mode);
    SdkNodeBuilder& streaming_mode(StreamingMode mode);

    template <class T>
    SdkNodeBuilder& input(const InputPort<T>& port) {
        return input<T>(port.id(), port.role());
    }
    template <class T>
    SdkNodeBuilder& output(const OutputPort<T>& port) {
        return output<T>(port.id(), port.role());
    }

    template <class T>
    SdkNodeBuilder& input(std::string id, std::string role = {}) {
        auto schema = ContractTraits<T>::schema();
        spec_.input_ports.push_back(
            {std::move(id), schema.schema_id, schema.schema_version, std::move(role)});
        input_schema(schema.schema_id);
        spec_.contract_payloads.push_back(std::move(schema));
        return *this;
    }
    template <class T>
    SdkNodeBuilder& output(std::string id, std::string role = {}) {
        auto schema = ContractTraits<T>::schema();
        spec_.output_ports.push_back(
            {std::move(id), schema.schema_id, schema.schema_version, std::move(role)});
        output_schema(schema.schema_id);
        spec_.contract_payloads.push_back(std::move(schema));
        return *this;
    }
    template <class T>
    SdkNodeBuilder& parameters() {
        auto schema = ContractTraits<T>::schema();
        parameter_schema(schema.schema_id);
        spec_.contract_payloads.push_back(std::move(schema));
        return *this;
    }

    [[nodiscard]] EditorNodeSpec build() const;

private:
    EditorNodeSpec spec_;
};

class PluginSdkBuilder {
public:
    PluginSdkBuilder(std::string plugin_id, std::string name, std::string version);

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
    InterfaceBindBuilder(std::string plugin_id, std::string name, std::string version);

    InterfaceBindBuilder& abi_version(std::string value);
    InterfaceBindBuilder& runtime_requirement(RuntimeRequirement requirement);
    InterfaceBindBuilder& payload(EditorPayloadSpec payload);
    template <class T>
    InterfaceBindBuilder& typed_payload(std::string schema_id, std::string schema_version,
                                        std::string description = {}) {
        return payload(openocean::plugin::typed_payload<T>(
            std::move(schema_id), std::move(schema_version), std::move(description)));
    }
    InterfaceBindBuilder& opaque_json_payload(std::string schema_id, std::string schema_version,
                                              std::string field_id = "payload",
                                              std::string description = {});
    InterfaceBindBuilder& artifact_payload(std::string schema_id, std::string schema_version,
                                           std::string field_id = "artifact",
                                           std::string description = {});
    InterfaceBindBuilder& node(EditorNodeSpec node);
    InterfaceBindBuilder& executor_kind(SdkExecutorKind kind);
    InterfaceBindBuilder& command_entrypoint(std::string value);
    InterfaceBindBuilder& shared_artifact_capability(bool enabled = true);
    InterfaceBindBuilder& sdk_log(SdkLogOptions options);
    InterfaceBindBuilder& license_text(std::string value);
    InterfaceBindBuilder& certification_fault_fixture(CertificationFaultFixture fixture);
    InterfaceBindBuilder& node_role(std::string node_id, PluginNodeRole role);
    InterfaceBindBuilder& node_activation_mode(std::string node_id, PluginNodeActivationMode mode);
    InterfaceBindBuilder& exec_outcome(std::string node_id, std::string outcome_id,
                                       std::string display_name,
                                       blueprint::ExecOutcomeClass outcome_class,
                                       bool terminal_allowed = false);
    InterfaceBindBuilder& adapter_contract(std::string node_id, AdapterContract contract);
    InterfaceBindBuilder& native_worker(std::filesystem::path source_executable,
                                        std::string package_entrypoint = {});
    InterfaceBindBuilder& python_worker(std::filesystem::path source_script,
                                        std::string package_entrypoint = "runtime/worker.py");
    InterfaceBindBuilder& generic_cli(std::filesystem::path source_executable,
                                      GenericCliMapping mapping,
                                      std::string package_entrypoint = {});

    [[nodiscard]] EditorPluginSpec build_spec() const;
    [[nodiscard]] PluginSdkPackage build_package() const;
    [[nodiscard]] PluginPackageSpec build_package_spec() const;

private:
    EditorPluginSpec spec_;
    SdkExecutorKind executor_kind_ = SdkExecutorKind::kInProcessCpp;
    std::string command_entrypoint_ = "${OPENOCEAN_PLUGIN_EXECUTABLE}";
    bool shared_artifacts_ = false;
    SdkLogOptions sdk_log_;
    std::string license_text_;
    std::optional<CertificationFaultFixture> certification_fault_fixture_;
    std::vector<PackageNodeContract> package_nodes_;
    PackageExecutionSpec package_execution_;
};

struct PluginSdkPackage {
    EditorPluginSpec spec;
    EditorExportResult export_result;
    PluginStubPackage stubs;
    SdkLogOptions sdk_log;
    std::optional<CertificationFaultFixture> certification_fault_fixture;
    std::string license_text;
    std::string package_spec_json;  // Legacy text input only; new authoring uses package_spec.
    std::optional<nlohmann::ordered_json> package_spec{};

    [[nodiscard]] bool ok() const noexcept { return export_result.ok() && stubs.ok(); }
    [[nodiscard]] const PluginManifest& manifest() const noexcept { return export_result.manifest; }
};

[[nodiscard]] Result<nlohmann::ordered_json> plugin_stub_body(
    const PluginStubDescriptor& descriptor);
[[nodiscard]] Result<std::optional<nlohmann::ordered_json>> sdk_package_spec_object(
    const PluginSdkPackage& package);

inline constexpr std::string_view kPluginPackageSpecFormat = "openocean.plugin_package_spec.v1";
inline constexpr std::string_view kPluginPackageSpecV2Format = "openocean.plugin_package_spec.v2";
inline constexpr std::string_view kPluginPackageSpecV3Format = "openocean.plugin_package_spec.v3";

[[nodiscard]] std::string_view to_string(PluginNodeRole role) noexcept;
[[nodiscard]] PluginNodeRole plugin_node_role_from_string(std::string_view text) noexcept;
[[nodiscard]] std::string_view to_string(PluginNodeActivationMode mode) noexcept;
[[nodiscard]] PluginNodeActivationMode plugin_node_activation_mode_from_string(
    std::string_view text) noexcept;
[[nodiscard]] std::string_view to_string(PackageExecutionKind kind) noexcept;
[[nodiscard]] PackageExecutionKind package_execution_kind_from_string(
    std::string_view text) noexcept;
[[nodiscard]] std::string_view to_string(CompositePortDirection direction) noexcept;
[[nodiscard]] CompositePortDirection composite_port_direction_from_string(
    std::string_view text) noexcept;
[[nodiscard]] std::string_view to_string(CompositePortKind kind) noexcept;
[[nodiscard]] CompositePortKind composite_port_kind_from_string(std::string_view text) noexcept;

struct PluginPackageSpec {
    std::string format = std::string(kPluginPackageSpecFormat);
    PluginSdkPackage plugin;
    std::vector<PackageNodeContract> nodes;
    PackageExecutionSpec execution;
};

struct WorkerArtifactSpec {
    std::string artifact_id;
    std::string schema_id;
    std::string schema_version = "1";
    std::string media_type = "application/octet-stream";
    std::string dtype;
    std::vector<std::uint64_t> shape;
    std::string layout = "row_major";
    bool ephemeral = true;
};

class WorkerInvocationContext {
public:
    WorkerInvocationContext() = default;

    [[nodiscard]] const std::string& run_id() const noexcept;
    [[nodiscard]] const std::string& node_id() const noexcept;
    [[nodiscard]] Result<artifact::ArtifactDescriptor> publish_artifact(
        const WorkerArtifactSpec& spec, const std::vector<std::uint8_t>& bytes);
    [[nodiscard]] Result<std::vector<std::uint8_t>> read_artifact(
        const artifact::ArtifactDescriptor& descriptor,
        std::size_t max_bytes = 512U * 1024U * 1024U) const;
    void add_diagnostic(SdkLogLevel level, std::string message, std::string code = {});

private:
    friend int run_cpp_model_worker(const PluginPackageSpec&, std::string_view, std::string_view,
                                    const std::function<Result<nlohmann::ordered_json>(
                                        const nlohmann::ordered_json&, WorkerInvocationContext&)>&,
                                    int, const char* const*);

    explicit WorkerInvocationContext(std::shared_ptr<void> state) : state_(std::move(state)) {}

    std::shared_ptr<void> state_;
};

using JsonModelExecutor = std::function<Result<nlohmann::ordered_json>(
    const nlohmann::ordered_json&, WorkerInvocationContext&)>;

[[nodiscard]] int run_cpp_model_worker(const PluginPackageSpec& package_spec,
                                       std::string_view input_schema_id,
                                       std::string_view output_schema_id,
                                       const JsonModelExecutor& executor, int argc,
                                       const char* const* argv);

template <class Request, class Response>
class CppModelPluginDefinition {
public:
    using Executor = Result<Response> (*)(const Request&, WorkerInvocationContext&);

    CppModelPluginDefinition(PluginPackageSpec package_spec, std::string input_schema_id,
                             std::string output_schema_id, Executor executor)
        : package_spec_(std::move(package_spec)),
          input_schema_id_(std::move(input_schema_id)),
          output_schema_id_(std::move(output_schema_id)),
          executor_(executor) {}

    [[nodiscard]] const PluginPackageSpec& package_spec() const noexcept { return package_spec_; }

    [[nodiscard]] int run_worker(int argc, const char* const* argv) const {
        JsonModelExecutor adapter =
            [this](const nlohmann::ordered_json& json,
                   WorkerInvocationContext& context) -> Result<nlohmann::ordered_json> {
            if (executor_ == nullptr) {
                return Result<nlohmann::ordered_json>::Error(
                    ErrorCode::kInvalidArgument, "C++ model plugin executor is not configured");
            }
            auto request = typed_payload_from_json_object<Request>(json);
            if (request.is_error()) {
                return Result<nlohmann::ordered_json>::Error(request.status());
            }
            auto response = executor_(request.value(), context);
            if (response.is_error()) {
                return Result<nlohmann::ordered_json>::Error(response.status());
            }
            return Result<nlohmann::ordered_json>::Ok(typed_payload_to_json(response.value()));
        };
        return run_cpp_model_worker(package_spec_, input_schema_id_, output_schema_id_, adapter,
                                    argc, argv);
    }

private:
    PluginPackageSpec package_spec_;
    std::string input_schema_id_;
    std::string output_schema_id_;
    Executor executor_ = nullptr;
};

template <class Request, class Response>
[[nodiscard]] CppModelPluginDefinition<Request, Response> make_cpp_model_plugin(
    PluginPackageSpec package_spec, std::string input_schema_id, std::string output_schema_id,
    typename CppModelPluginDefinition<Request, Response>::Executor executor) {
    return CppModelPluginDefinition<Request, Response>(
        std::move(package_spec), std::move(input_schema_id), std::move(output_schema_id), executor);
}

[[nodiscard]] contracts::ContractValidationResult validate_plugin_package_spec(
    const PluginPackageSpec& spec);
[[nodiscard]] nlohmann::ordered_json plugin_package_spec_to_json(const PluginPackageSpec& spec);
[[nodiscard]] Result<PluginPackageSpec> plugin_package_spec_from_json_object(
    const nlohmann::ordered_json& value);
[[nodiscard]] Result<PluginPackageSpec> plugin_package_spec_from_json(std::string_view text);

[[nodiscard]] contracts::ContractValidationResult validate_stub_package(
    const PluginStubPackage& package);
[[nodiscard]] contracts::ContractValidationResult validate_generated_files(
    const std::vector<GeneratedFile>& files);

[[nodiscard]] PluginStubDescriptor build_cpp_sdk_stub_descriptor(const EditorPluginSpec& spec);
[[nodiscard]] PluginStubDescriptor build_python_pydantic_stub_descriptor(
    const EditorPluginSpec& plugin, const EditorPayloadSpec& payload, std::string class_name);
[[nodiscard]] PluginStubDescriptor build_command_executable_stub_descriptor(
    const EditorPluginSpec& plugin, const EditorNodeSpec& node, std::string executable_token);
[[nodiscard]] PluginStubDescriptor build_process_worker_stub_descriptor(
    const EditorPluginSpec& plugin, const EditorNodeSpec& node, std::string executable_token,
    bool shared_artifacts);
[[nodiscard]] std::filesystem::path generated_stub_relative_path(
    const PluginStubDescriptor& descriptor);

[[nodiscard]] InterfaceBindBuilder interface_bind(std::string plugin_id, std::string name,
                                                  std::string version);
[[nodiscard]] PluginSdkPackage build_sdk_package_from_spec(
    const EditorPluginSpec& spec, SdkExecutorKind executor_kind = SdkExecutorKind::kInProcessCpp,
    const std::string& command_entrypoint = "${OPENOCEAN_PLUGIN_EXECUTABLE}",
    bool shared_artifacts = false, SdkLogOptions sdk_log = {});
// Explicit native dependency closure. Digests detect content changes; they are not signatures.
[[nodiscard]] Result<PackageRuntimeFile> lock_package_runtime_file(
    const std::filesystem::path& source, std::string relative_path);
[[nodiscard]] Result<std::vector<GeneratedFile>> read_package_runtime_files(
    const PackageExecutionSpec& execution);
[[nodiscard]] std::vector<GeneratedFile> generate_sdk_files(const PluginSdkPackage& package,
                                                            const ApkgBuildOptions& options = {});
[[nodiscard]] Result<ApkgPackage> build_apkg_package(const PluginSdkPackage& package,
                                                     const std::filesystem::path& package_root,
                                                     const ApkgBuildOptions& options = {});
[[nodiscard]] Result<ApkgPackage> pack_apkg_archive(const std::filesystem::path& package_root,
                                                    const std::filesystem::path& archive_path);
[[nodiscard]] Result<ApkgPackage> build_composite_apkg_archive(
    const PluginPackageSpec& spec, const std::filesystem::path& archive_path,
    const CompositeApkgBuildOptions& options);
[[nodiscard]] Result<ApkgPackage> inspect_apkg_package(const std::filesystem::path& package_root);
[[nodiscard]] Result<InstalledPluginPackage> install_apkg_package(
    const std::filesystem::path& package_root, const PluginInstallOptions& options);
[[nodiscard]] Result<RemovedPluginPackage> uninstall_apkg_package(
    std::string_view plugin_id, std::string_view plugin_version,
    const PluginInstallOptions& options);

[[nodiscard]] PluginSdkPackage build_arithmetic_example_plugin_package();
[[nodiscard]] PluginSdkPackage build_core_chain_process_worker_package(
    std::string worker_entrypoint);
[[nodiscard]] compiler::ExecutionPlan arithmetic_example_execution_plan(
    std::string node_id = "arithmetic_sum");
[[nodiscard]] std::vector<std::uint8_t> arithmetic_example_input_payload(double lhs, double rhs);
[[nodiscard]] Status install_arithmetic_example_executor(runtime::NodeExecutorRegistry& registry);

}  // namespace openocean::plugin
