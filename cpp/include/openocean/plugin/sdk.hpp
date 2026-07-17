#pragma once

#include "editor_exporter.hpp"
#include "openocean/base/status.hpp"
#include "openocean/base/result.hpp"
#include "openocean/compiler/execution_plan.hpp"
#include "openocean/contracts/contract_validation.hpp"
#include "hot_reload.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/wire/stable_abi.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace openocean::plugin {

#define OPENOCEAN_DETAIL_JOIN_IMPL(lhs, rhs) lhs##rhs
#define OPENOCEAN_DETAIL_JOIN(lhs, rhs) OPENOCEAN_DETAIL_JOIN_IMPL(lhs, rhs)
#define OPENOCEAN_PLUGIN_BINDING(name)                                             \
    ::openocean::plugin::PluginPackageSpec                                         \
        OPENOCEAN_DETAIL_JOIN(openocean_plugin_binding_, name)()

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

inline constexpr std::string_view kCoreChainPluginId =
    "openocean.example.core_chain";
inline constexpr std::string_view kCoreChainPluginVersion = "1.0.0";
inline constexpr std::string_view kCoreChainNodeId =
    "Example.CoreChain.Sum";
inline constexpr std::string_view kCoreChainRequestSchemaId =
    "openocean.core_chain.sum_request.v1";
inline constexpr std::string_view kCoreChainResultSchemaId =
    "openocean.core_chain.sum_result.v1";
inline constexpr std::string_view kCoreChainRequestTypeId =
    "openocean.core_chain.SumRequest";
inline constexpr std::string_view kCoreChainResultTypeId =
    "openocean.core_chain.SumResult";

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
[[nodiscard]] PluginStubTarget plugin_stub_target_from_string(
    std::string_view text) noexcept;

enum class SdkExecutorKind {
    kUnknown = 0,
    kInProcessCpp,
    kPythonPydantic,
    kCommandExecutable,
    kProcessWorker,
    kBlueprintProgram,
};

[[nodiscard]] std::string_view to_string(SdkExecutorKind kind) noexcept;
[[nodiscard]] SdkExecutorKind sdk_executor_kind_from_string(
    std::string_view text) noexcept;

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
    std::string field_path;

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

struct PackageExecutionSpec {
    PackageExecutionKind kind = PackageExecutionKind::kUnknown;
    std::string entrypoint;
    std::filesystem::path source_executable;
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
    std::string payload_json = "{}";
    std::uint64_t timeout_ms = 1000;
    std::size_t max_message_bytes = 1024U * 1024U;
};

struct CertificationFaultFixture {
    std::string format = std::string(kCertificationFaultFixtureFormat);
    std::uint32_t format_version = kCertificationFaultFixtureVersion;
    std::string healthy_payload_json = R"({"lhs":20,"rhs":22})";
    std::vector<CertificationFaultCase> cases;
};

[[nodiscard]] contracts::ContractValidationResult
validate_certification_fault_fixture(const CertificationFaultFixture& fixture);
[[nodiscard]] nlohmann::ordered_json certification_fault_fixture_to_json(
    const CertificationFaultFixture& fixture);
[[nodiscard]] Result<CertificationFaultFixture>
certification_fault_fixture_from_json(std::string_view text);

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
    std::filesystem::path relative_log_path = std::filesystem::path("logs") /
                                              "openocean_sdk.log";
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
struct IsStringLike : std::bool_constant<
    std::is_same_v<std::decay_t<T>, std::string> ||
    std::is_same_v<std::decay_t<T>, std::string_view> ||
    std::is_same_v<std::decay_t<T>, const char*> ||
    std::is_same_v<std::decay_t<T>, char*>> {};

template <class T>
struct IsJsonLike : std::bool_constant<
    std::is_same_v<std::decay_t<T>, nlohmann::json> ||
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
    } else if constexpr (kIsVector<U> &&
                         std::is_floating_point_v<std::decay_t<VectorValueT<U>>>) {
        return contracts::PayloadValueType::kArrayFloat64;
    } else if constexpr (IsArtifactDescriptor<U>::value) {
        return contracts::PayloadValueType::kArtifactRef;
    } else {
        return contracts::PayloadValueType::kJson;
    }
}

class SdkSchemaArchive {
public:
    SdkSchemaArchive(std::string schema_id,
                     std::string schema_version,
                     std::string description = {},
                     bool capture_defaults = false)
        : schema_id_(std::move(schema_id)),
          schema_version_(std::move(schema_version)),
          description_(std::move(description)),
          capture_defaults_(capture_defaults) {}

    template <class T>
    void field(std::string id, T& value, SdkCodecFieldOptions options = {}) {
        using U = OptionalValueT<T>;
        if constexpr (!IsJsonLike<U>::value && !IsArtifactDescriptor<U>::value &&
                      !kIsVector<U> &&
                      requires(SdkSchemaArchive& archive, U& nested) {
                          openocean_codec(archive, nested);
                      }) {
            const auto path = qualified_path(id);
            EditorFieldGroupSpec group;
            group.path = path;
            group.parent_path = prefix_;
            group.display_name = options.display_name.empty() ? id : std::move(options.display_name);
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
        spec.display_name = options.display_name.empty() ? std::move(id) : std::move(options.display_name);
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
                if (value.has_value()) spec.default_value = default_json(*value).dump();
            } else if constexpr (!IsArtifactDescriptor<T>::value) {
                spec.default_value = default_json(value).dump();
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
            return static_cast<std::int64_t>(value);
        } else if constexpr (std::is_floating_point_v<U>) {
            return static_cast<double>(value);
        } else if constexpr (kIsVector<U>) {
            nlohmann::ordered_json array = nlohmann::ordered_json::array();
            for (const auto& item : value) array.push_back(default_json(item));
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
    void field(std::string id, const T& value, SdkCodecFieldOptions options = {}) {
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
            return static_cast<std::int64_t>(value);
        } else if constexpr (std::is_floating_point_v<U>) {
            return static_cast<double>(value);
        } else if constexpr (kIsVector<U>) {
            nlohmann::ordered_json array = nlohmann::ordered_json::array();
            for (const auto& item : value) {
                array.push_back(to_json_value(item));
            }
            return array;
        } else if constexpr (IsJsonLike<U>::value) {
            return value;
        } else if constexpr (IsArtifactDescriptor<U>::value) {
            return nlohmann::ordered_json::parse(
                artifact::artifact_descriptor_to_json(value),
                nullptr,
                false);
        } else {
            return object_to_json(value);
        }
    }

    nlohmann::ordered_json json_ = nlohmann::ordered_json::object();
};

}  // namespace detail

template <class T>
[[nodiscard]] EditorPayloadSpec typed_payload(std::string schema_id,
                                              std::string schema_version,
                                              std::string description = {}) {
    static_assert(std::is_default_constructible_v<T>,
                  "OpenOcean typed_payload<T> v1 requires a default-constructible T so schema generation can call openocean_codec without a live plugin object.");
    T value{};
    detail::SdkSchemaArchive archive(std::move(schema_id),
                                     std::move(schema_version),
                                     std::move(description));
    openocean_codec(archive, value);
    return archive.build();
}

template <class T>
[[nodiscard]] EditorPayloadSpec typed_payload_from_value(
    T value,
    std::string schema_id,
    std::string schema_version,
    std::string description = {}) {
    detail::SdkSchemaArchive archive(std::move(schema_id),
                                     std::move(schema_version),
                                     std::move(description),
                                     true);
    openocean_codec(archive, value);
    return archive.build();
}

template <class T>
[[nodiscard]] nlohmann::ordered_json typed_payload_to_json(const T& value) {
    detail::SdkJsonArchive archive;
    archive.field("payload", value);
    auto root = archive.json();
    return root.at("payload");
}

template <class T>
[[nodiscard]] Result<wire::PayloadEnvelope> make_typed_payload_envelope(
    const contracts::PayloadSchema& schema,
    std::string message_name,
    const T& value,
    const wire::BinaryCodecLimits& limits = {}) {
    detail::SdkJsonArchive archive;
    auto copy = value;
    openocean_codec(archive, copy);
    return wire::make_inline_payload_envelope(schema,
                                              std::move(message_name),
                                              archive.dump(),
                                              limits);
}

[[nodiscard]] EditorPayloadSpec opaque_json_payload(
    std::string schema_id,
    std::string schema_version,
    std::string field_id = "payload",
    std::string description = {});
[[nodiscard]] EditorPayloadSpec artifact_payload(
    std::string schema_id,
    std::string schema_version,
    std::string field_id = "artifact",
    std::string description = {});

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

    SdkNodeBuilder& parameter_schema(std::string schema_id);
    SdkNodeBuilder& input_schema(std::string schema_id);
    SdkNodeBuilder& output_schema(std::string schema_id);
    SdkNodeBuilder& input_mode(InputMode mode);
    SdkNodeBuilder& streaming_mode(StreamingMode mode);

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
    template <class T>
    InterfaceBindBuilder& typed_payload(std::string schema_id,
                                        std::string schema_version,
                                        std::string description = {}) {
        return payload(openocean::plugin::typed_payload<T>(std::move(schema_id),
                                                           std::move(schema_version),
                                                           std::move(description)));
    }
    InterfaceBindBuilder& opaque_json_payload(std::string schema_id,
                                              std::string schema_version,
                                              std::string field_id = "payload",
                                              std::string description = {});
    InterfaceBindBuilder& artifact_payload(std::string schema_id,
                                           std::string schema_version,
                                           std::string field_id = "artifact",
                                           std::string description = {});
    InterfaceBindBuilder& node(EditorNodeSpec node);
    InterfaceBindBuilder& executor_kind(SdkExecutorKind kind);
    InterfaceBindBuilder& command_entrypoint(std::string value);
    InterfaceBindBuilder& shared_artifact_capability(bool enabled = true);
    InterfaceBindBuilder& sdk_log(SdkLogOptions options);
    InterfaceBindBuilder& license_text(std::string value);
    InterfaceBindBuilder& certification_fault_fixture(
        CertificationFaultFixture fixture);
    InterfaceBindBuilder& node_role(std::string node_id, PluginNodeRole role);
    InterfaceBindBuilder& node_activation_mode(
        std::string node_id, PluginNodeActivationMode mode);
    InterfaceBindBuilder& exec_outcome(
        std::string node_id,
        std::string outcome_id,
        std::string display_name,
        blueprint::ExecOutcomeClass outcome_class,
        bool terminal_allowed = false);
    InterfaceBindBuilder& adapter_contract(std::string node_id,
                                           AdapterContract contract);
    InterfaceBindBuilder& native_worker(std::filesystem::path source_executable,
                                        std::string package_entrypoint = {});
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
    std::string package_spec_json;

    [[nodiscard]] bool ok() const noexcept {
        return export_result.ok() && stubs.ok();
    }
    [[nodiscard]] const PluginManifest& manifest() const noexcept {
        return export_result.manifest;
    }
};

inline constexpr std::string_view kPluginPackageSpecFormat =
    "openocean.plugin_package_spec.v1";
inline constexpr std::string_view kPluginPackageSpecV2Format =
    "openocean.plugin_package_spec.v2";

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
[[nodiscard]] CompositePortKind composite_port_kind_from_string(
    std::string_view text) noexcept;

struct PluginPackageSpec {
    std::string format = std::string(kPluginPackageSpecFormat);
    PluginSdkPackage plugin;
    std::vector<PackageNodeContract> nodes;
    PackageExecutionSpec execution;
};

[[nodiscard]] contracts::ContractValidationResult validate_plugin_package_spec(
    const PluginPackageSpec& spec);
[[nodiscard]] nlohmann::ordered_json plugin_package_spec_to_json(
    const PluginPackageSpec& spec);
[[nodiscard]] Result<PluginPackageSpec> plugin_package_spec_from_json(
    std::string_view text);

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
[[nodiscard]] PluginStubDescriptor build_process_worker_stub_descriptor(
    const EditorPluginSpec& plugin,
    const EditorNodeSpec& node,
    std::string executable_token,
    bool shared_artifacts);
[[nodiscard]] std::filesystem::path generated_stub_relative_path(
    const PluginStubDescriptor& descriptor);

[[nodiscard]] InterfaceBindBuilder interface_bind(std::string plugin_id,
                                                  std::string name,
                                                  std::string version);
[[nodiscard]] PluginSdkPackage build_sdk_package_from_spec(
    const EditorPluginSpec& spec,
    SdkExecutorKind executor_kind = SdkExecutorKind::kInProcessCpp,
    std::string command_entrypoint = "${OPENOCEAN_PLUGIN_EXECUTABLE}",
    bool shared_artifacts = false,
    SdkLogOptions sdk_log = {});
[[nodiscard]] std::vector<GeneratedFile> generate_sdk_files(
    const PluginSdkPackage& package,
    const ApkgBuildOptions& options = {});
[[nodiscard]] Result<ApkgPackage> build_apkg_package(
    const PluginSdkPackage& package,
    const std::filesystem::path& package_root,
    const ApkgBuildOptions& options = {});
[[nodiscard]] Result<ApkgPackage> pack_apkg_archive(
    const std::filesystem::path& package_root,
    const std::filesystem::path& archive_path);
[[nodiscard]] Result<ApkgPackage> build_composite_apkg_archive(
    const PluginPackageSpec& spec,
    const std::filesystem::path& archive_path,
    const CompositeApkgBuildOptions& options);
[[nodiscard]] Result<ApkgPackage> inspect_apkg_package(
    const std::filesystem::path& package_root);
[[nodiscard]] Result<InstalledPluginPackage> install_apkg_package(
    const std::filesystem::path& package_root,
    const PluginInstallOptions& options);
[[nodiscard]] Result<RemovedPluginPackage> uninstall_apkg_package(
    std::string_view plugin_id,
    std::string_view plugin_version,
    const PluginInstallOptions& options);

[[nodiscard]] PluginSdkPackage build_arithmetic_example_plugin_package();
[[nodiscard]] PluginSdkPackage build_core_chain_process_worker_package(
    std::string worker_entrypoint);
[[nodiscard]] compiler::ExecutionPlan arithmetic_example_execution_plan(
    std::string node_id = "arithmetic_sum");
[[nodiscard]] runtime::RunContext::DataPayload arithmetic_example_input_payload(
    double lhs,
    double rhs);
[[nodiscard]] Status install_arithmetic_example_executor(
    runtime::NodeExecutorRegistry& registry);

}  // namespace openocean::plugin
