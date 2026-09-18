#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "openocean/blueprint/document.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/plugin/runtime_resolver.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/plugin/sdk_authoring.hpp"
#include "openocean/project/models.hpp"
#include "openocean/wire/stable_abi.hpp"

using namespace openocean;
using namespace openocean::plugin;

namespace sdk_codec_fixture {

struct Environment {
    std::string model;
    std::vector<double> depths;
};

struct NestedSimulationInput {
    std::string run_type;
    std::optional<double> frequency_hz;
    Environment environment;
    std::vector<double> sample_positions;
};

template <class Archive>
void openocean_codec(Archive& ar, Environment& value) {
    SdkCodecFieldOptions model_options;
    model_options.display_name = "Environment model";
    model_options.importance = EditorFieldImportance::kPrimary;
    ar.field("model", value.model, model_options);
    ar.field("depths", value.depths);
}

template <class Archive>
void openocean_codec(Archive& ar, NestedSimulationInput& value) {
    ar.field("run_type", value.run_type);
    ar.field("frequency_hz", value.frequency_hz);
    SdkCodecFieldOptions environment_options;
    environment_options.display_name = "Environment";
    environment_options.importance = EditorFieldImportance::kPrimary;
    environment_options.expansion = EditorGroupExpansion::kExpanded;
    ar.field("environment", value.environment, environment_options);
    ar.field("sample_positions", value.sample_positions);
}

}  // namespace sdk_codec_fixture

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_sdk_toolchain_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

bool has_code(const contracts::ContractValidationResult& result, const std::string& code) {
    return std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                       [&](const auto& diagnostic) { return diagnostic.code == code; });
}

const GeneratedFile* find_file(const std::vector<GeneratedFile>& files, const std::string& path) {
    const auto it = std::find_if(files.begin(), files.end(), [&](const auto& file) {
        return file.relative_path.generic_string() == path;
    });
    return it == files.end() ? nullptr : &(*it);
}

const GeneratedFile* find_file(const std::vector<GeneratedFile>& files, GeneratedFileKind kind) {
    const auto it = std::find_if(files.begin(), files.end(),
                                 [&](const auto& file) { return file.kind == kind; });
    return it == files.end() ? nullptr : &(*it);
}

void write_text(const std::filesystem::path& path, std::string_view content) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    REQUIRE(file.is_open());
    file.write(content.data(), static_cast<std::streamsize>(content.size()));
}

std::string sdk_file_digest(std::string_view content) {
    hashing::HashBuilder builder;
    builder.update("openocean.sdk.file.v1");
    builder.update(content);
    return "xxh256:" + builder.finalize().to_hex();
}

std::string sdk_package_digest(const std::map<std::string, std::string>& digests) {
    hashing::HashBuilder builder;
    builder.update("openocean.sdk.apkg.v1");
    for (const auto& [path, digest] : digests) {
        builder.update(path);
        builder.update("\n");
        builder.update(digest);
        builder.update("\n");
    }
    return "xxh256:" + builder.finalize().to_hex();
}

void rewrite_packaged_file(const std::filesystem::path& root,
                           const std::filesystem::path& relative_path, std::string_view content) {
    write_text(root / relative_path, content);

    std::ifstream input(root / "digests.json", std::ios::binary);
    REQUIRE(input.is_open());
    auto digests_json = nlohmann::json::parse(input);
    auto& files = digests_json.at("files");
    files[relative_path.generic_string()] = sdk_file_digest(content);

    std::map<std::string, std::string> digests;
    for (const auto& [path, value] : files.items()) {
        REQUIRE(value.is_string());
        digests[path] = value.get<std::string>();
    }
    digests_json["package_digest"] = sdk_package_digest(digests);
    write_text(root / "digests.json", digests_json.dump());
}

EditorPayloadSpec toolchain_payload() {
    EditorFieldSpec rhs;
    rhs.id = "rhs";
    rhs.type = contracts::PayloadValueType::kFloat64;
    rhs.required = true;
    rhs.display_order = 2;

    EditorFieldSpec lhs;
    lhs.id = "lhs";
    lhs.type = contracts::PayloadValueType::kFloat64;
    lhs.required = true;
    lhs.display_order = 1;

    return SdkPayloadBuilder("example.sdk.sum_request.v1", "1")
        .description("SDK toolchain request")
        .field(std::move(rhs))
        .field(std::move(lhs))
        .build();
}

EditorNodeSpec toolchain_node() {
    return SdkNodeBuilder("Example.Sdk.Sum", "SDK Sum")
        .input_schema("example.sdk.sum_request.v1")
        .output_schema("example.sdk.sum_request.v1")
        .input_mode(InputMode::kMemory)
        .streaming_mode(StreamingMode::kNone)
        .build();
}

project::BlueprintAsset composite_asset(std::string_view asset_id) {
    blueprint::Graph graph;
    graph.id = "composite.pipeline";
    auto document = blueprint::BlueprintDocument::from_graph(std::move(graph));
    REQUIRE(document.ok());
    auto parsed_id = project::AssetId::parse(asset_id);
    REQUIRE(parsed_id.ok());

    project::BlueprintAsset asset;
    asset.asset_id = std::move(parsed_id).value();
    asset.display_name = "Composite Pipeline";
    asset.document = std::move(document).value();
    REQUIRE(asset.validate().ok());
    return asset;
}

std::string first_interface_hash(const ApkgPackage& package) {
    const auto* metadata = find_file(package.files, "package.json");
    REQUIRE(metadata != nullptr);
    const auto parsed = nlohmann::json::parse(metadata->content);
    REQUIRE(parsed.at("interfaces").is_array());
    REQUIRE_FALSE(parsed.at("interfaces").empty());
    return parsed.at("interfaces").at(0).at("interface_hash").get<std::string>();
}

}  // namespace

TEST_CASE("SDK Toolchain: interface_bind emits stable package and generated files",
          "[unit][plugin][sdk][toolchain]") {
    auto package =
        interface_bind("openocean.example.sdk_toolchain", "SDK Toolchain Example", "1.0.0")
            .abi_version("m20-sdk")
            .runtime_requirement(RuntimeRequirement{"openocean.runtime", ">=0.20"})
            .payload(toolchain_payload())
            .node(toolchain_node())
            .executor_kind(SdkExecutorKind::kCommandExecutable)
            .command_entrypoint("${SDK_TOOL}")
            .build_package();

    REQUIRE(package.ok());
    REQUIRE(package.manifest().plugin_id == "openocean.example.sdk_toolchain");
    REQUIRE(package.manifest().version == "1.0.0");
    REQUIRE(package.stubs.descriptors.size() == 3);

    const auto files = generate_sdk_files(package);
    REQUIRE(validate_generated_files(files).ok());
    REQUIRE(find_file(files, "manifest.json") != nullptr);
    REQUIRE(find_file(files, "schemas/example_sdk_sum_request_v1.json") != nullptr);
    const auto* interface_file = find_file(files, "interfaces/example_sdk_sum_request_v1.json");
    REQUIRE(interface_file != nullptr);
    const auto interface_json = nlohmann::json::parse(interface_file->content);
    REQUIRE(interface_json.at("stable_abi_version") == wire::kStableAbiVersion);
    REQUIRE(interface_json.at("payload_encoding") == wire::kStablePayloadEncoding);
    REQUIRE(interface_json.at("interface_hash").get<std::string>().find("xxh256:") == 0);
    REQUIRE(find_file(files, "editor/payloads/example_sdk_sum_request_v1.json") != nullptr);
    REQUIRE(find_file(files, "samples/graph.json") != nullptr);

    const auto* sample = find_file(files, "samples/input.json");
    REQUIRE(sample != nullptr);
    REQUIRE(sample->content.find("\"lhs\"") < sample->content.find("\"rhs\""));

    const auto python = std::find_if(files.begin(), files.end(), [](const auto& file) {
        return file.kind == GeneratedFileKind::kPythonStub;
    });
    REQUIRE(python != files.end());
    REQUIRE(python->content.find("BaseModel") != std::string::npos);
    REQUIRE(python->content.find("lhs: float") != std::string::npos);
}

TEST_CASE("SDK Toolchain: authoring index summarizes generated package facts",
          "[unit][plugin][sdk][toolchain][authoring]") {
    auto package =
        interface_bind("openocean.example.sdk_authoring", "SDK Authoring Example", "1.0.0")
            .abi_version("m20-sdk")
            .payload(toolchain_payload())
            .node(toolchain_node())
            .executor_kind(SdkExecutorKind::kProcessWorker)
            .command_entrypoint("${SDK_AUTHORING_WORKER}")
            .shared_artifact_capability(true)
            .build_package();
    REQUIRE(package.ok());

    const auto files = generate_sdk_files(package);
    const auto index = build_sdk_authoring_index(package, files);

    REQUIRE(index.ok());
    REQUIRE(index.plugin_id == "openocean.example.sdk_authoring");
    REQUIRE(index.plugin_version == "1.0.0");
    REQUIRE(index.stable_abi_version == wire::kStableAbiVersion);
    REQUIRE(index.payload_encoding == wire::kStablePayloadEncoding);
    REQUIRE(index.artifacts.size() == files.size());

    const auto* interface_artifact =
        find_authoring_artifact(index, "interfaces/example_sdk_sum_request_v1.json");
    REQUIRE(interface_artifact != nullptr);
    REQUIRE(interface_artifact->role == "stable_interface");
    REQUIRE(interface_artifact->schema_id == "example.sdk.sum_request.v1");
    REQUIRE(interface_artifact->interface_hash.find("xxh256:") == 0);
    REQUIRE(interface_artifact->digest.find("xxh256:") == 0);

    const auto* generated_worker = find_file(files, GeneratedFileKind::kProcessWorkerStub);
    REQUIRE(generated_worker != nullptr);
    const auto* worker_stub =
        find_authoring_artifact(index, generated_worker->relative_path.generic_string());
    REQUIRE(worker_stub != nullptr);
    REQUIRE(worker_stub->role == "process_worker_stub");
    REQUIRE(worker_stub->protocol == "openocean.process_worker.v3");

    const auto* sample_payload = find_authoring_artifact(index, "samples/input.json");
    REQUIRE(sample_payload != nullptr);
    REQUIRE(sample_payload->role == "sample_payload");
    REQUIRE(sample_payload->required_for_package);
}

TEST_CASE("SDK Toolchain: authoring index rejects missing required generated files",
          "[unit][plugin][sdk][toolchain][authoring][defensive]") {
    auto package = interface_bind("openocean.example.sdk_authoring_missing",
                                  "SDK Authoring Missing Example", "1.0.0")
                       .payload(toolchain_payload())
                       .node(toolchain_node())
                       .executor_kind(SdkExecutorKind::kCommandExecutable)
                       .command_entrypoint("${SDK_AUTHORING_TOOL}")
                       .build_package();
    REQUIRE(package.ok());

    auto files = generate_sdk_files(package);
    files.erase(std::remove_if(files.begin(), files.end(),
                               [](const auto& file) {
                                   return file.relative_path.generic_string() ==
                                          "interfaces/example_sdk_sum_request_v1.json";
                               }),
                files.end());

    const auto index = build_sdk_authoring_index(package, files);
    REQUIRE_FALSE(index.ok());
    REQUIRE(has_code(index.validation, "OO-SDK-AUTHORING-003"));
}

TEST_CASE("SDK Toolchain: interface_bind can declare developer log policy",
          "[unit][plugin][sdk][toolchain][log]") {
    SdkLogOptions log;
    log.enabled = true;
    log.minimum_level = SdkLogLevel::kDebug;
    log.capture_stdout = true;
    log.capture_stderr = true;
    log.include_payload_summary = true;
    log.include_artifact_summary = true;
    log.max_bytes_per_run = 32U * 1024U;
    log.relative_log_path = std::filesystem::path("logs") / "developer.log";
    log.attributes = {{"purpose", "developer_inspection"}};

    auto package = interface_bind("openocean.example.sdk_log", "SDK Log Example", "1.0.0")
                       .payload(toolchain_payload())
                       .node(toolchain_node())
                       .executor_kind(SdkExecutorKind::kCommandExecutable)
                       .command_entrypoint("${SDK_LOG_TOOL}")
                       .sdk_log(log)
                       .build_package();

    REQUIRE(package.ok());
    REQUIRE(package.sdk_log == log);
    REQUIRE(to_string(package.sdk_log.minimum_level) == std::string_view("debug"));
    REQUIRE(sdk_log_level_from_string("warning") == SdkLogLevel::kWarning);

    const auto files = generate_sdk_files(package);
    REQUIRE(validate_generated_files(files).ok());
    const auto* readme = find_file(files, "logs/README.md");
    REQUIRE(readme != nullptr);
    REQUIRE(readme->kind == GeneratedFileKind::kDeveloperLog);
    REQUIRE(readme->content.find("RunSnapshot") != std::string::npos);
    const auto* example = find_file(files, "logs/openocean_sdk.log.example");
    REQUIRE(example != nullptr);
    REQUIRE(example->content.find("worker initialized") != std::string::npos);

    TempRoot temp;
    auto built = build_apkg_package(package, temp.path / "sdk-log.apkg");
    REQUIRE(built.ok());
    const auto metadata =
        nlohmann::json::parse(find_file(built.value().files, "package.json")->content);
    REQUIRE(metadata.at("sdk_log").at("enabled") == true);
    REQUIRE(metadata.at("sdk_log").at("minimum_level") == "debug");
    REQUIRE(metadata.at("sdk_log").at("relative_log_path") == "logs/developer.log");
    REQUIRE(metadata.at("sdk_log").at("max_bytes_per_run") == 32768);
}

TEST_CASE("SDK Toolchain: typed payload ADL codec generates schema and envelope",
          "[unit][plugin][sdk][toolchain][typed_codec]") {
    using sdk_codec_fixture::NestedSimulationInput;

    auto payload_spec = typed_payload<NestedSimulationInput>(
        "example.sdk.nested_simulation_input.v1", "1", "Nested simulation typed payload");
    REQUIRE(payload_spec.fields.size() == 5);
    REQUIRE(payload_spec.fields[0].id == "run_type");
    REQUIRE(payload_spec.fields[0].type == contracts::PayloadValueType::kString);
    REQUIRE(payload_spec.fields[1].id == "frequency_hz");
    REQUIRE(payload_spec.fields[1].type == contracts::PayloadValueType::kFloat64);
    REQUIRE_FALSE(payload_spec.fields[1].required);
    REQUIRE(payload_spec.fields[2].id == "environment.model");
    REQUIRE(payload_spec.fields[2].parent_path == "environment");
    REQUIRE(payload_spec.fields[2].importance == EditorFieldImportance::kPrimary);
    REQUIRE(payload_spec.fields[3].id == "environment.depths");
    REQUIRE(payload_spec.fields[3].parent_path == "environment");
    REQUIRE(payload_spec.fields[4].id == "sample_positions");
    REQUIRE(payload_spec.fields[4].type == contracts::PayloadValueType::kArrayFloat64);
    REQUIRE(payload_spec.groups.size() == 1);
    REQUIRE(payload_spec.groups[0].path == "environment");
    REQUIRE(payload_spec.groups[0].display_name == "Environment");
    REQUIRE(payload_spec.groups[0].importance == EditorFieldImportance::kPrimary);
    REQUIRE(payload_spec.groups[0].expansion == EditorGroupExpansion::kExpanded);

    NestedSimulationInput value;
    value.run_type = "TL";
    value.environment.model = "range-dependent";
    value.environment.depths = {10.0, 30.0};
    value.sample_positions = {1000.0, 2000.0};

    const auto payload_with_defaults =
        typed_payload_from_value(value, "example.sdk.nested_simulation_input.defaults.v1", "1");
    REQUIRE(payload_with_defaults.fields[0].default_value_object == nlohmann::json("TL"));
    REQUIRE(payload_with_defaults.fields[2].default_value_object ==
            nlohmann::json("range-dependent"));
    REQUIRE(payload_with_defaults.fields[3].default_value_object ==
            nlohmann::json::array({10.0, 30.0}));

    const auto payload_json = typed_payload_to_json(value);
    REQUIRE(payload_json.at("environment").at("model") == "range-dependent");
    REQUIRE(payload_json.at("sample_positions").size() == 2);
    auto typed_round_trip = typed_payload_from_json<NestedSimulationInput>(payload_json.dump());
    REQUIRE(typed_round_trip.ok());
    REQUIRE(typed_round_trip.value().run_type == "TL");
    REQUIRE_FALSE(typed_round_trip.value().frequency_hz.has_value());
    REQUIRE(typed_round_trip.value().environment.model == "range-dependent");
    REQUIRE(typed_round_trip.value().environment.depths == std::vector<double>{10.0, 30.0});

    auto missing_required = typed_payload_from_json<NestedSimulationInput>(
        R"({"run_type":"TL","environment":{"model":"m"},"sample_positions":[]})");
    REQUIRE(missing_required.is_error());
    REQUIRE(missing_required.status().code() == ErrorCode::kFieldMissing);
    REQUIRE(missing_required.status().field_path() == "environment.depths");

    auto wrong_type = typed_payload_from_json<NestedSimulationInput>(
        R"({"run_type":7,"environment":{"model":"m","depths":[]},"sample_positions":[]})");
    REQUIRE(wrong_type.is_error());
    REQUIRE(wrong_type.status().code() == ErrorCode::kTypeMismatch);
    REQUIRE(wrong_type.status().field_path() == "run_type");

    const auto schema = export_editor_payload_schema(payload_spec);
    auto envelope = make_typed_payload_envelope(schema, "NestedSimulationInput", value);
    REQUIRE(envelope.ok());
    REQUIRE(envelope.value().interface_hash == wire::interface_hash_for_schema(schema));
    auto decoded = wire::decode_json_payload(schema, envelope.value().inline_payload);
    REQUIRE(decoded.ok());
    const auto decoded_json = nlohmann::json::parse(decoded.value());
    REQUIRE(decoded_json.at("run_type") == "TL");
    REQUIRE(decoded_json.at("environment").at("depths").size() == 2);
    REQUIRE_FALSE(decoded_json.contains("frequency_hz"));

    auto package =
        interface_bind("openocean.example.typed_codec", "Typed Codec Example", "1.0.0")
            .typed_payload<NestedSimulationInput>("example.sdk.nested_simulation_input.v1", "1",
                                                  "Nested simulation typed payload")
            .node(SdkNodeBuilder("Example.Typed.Codec", "Typed Codec")
                      .input_schema("example.sdk.nested_simulation_input.v1")
                      .output_schema("example.sdk.nested_simulation_input.v1")
                      .build())
            .executor_kind(SdkExecutorKind::kCommandExecutable)
            .command_entrypoint("${TYPED_CODEC_TOOL}")
            .build_package();
    REQUIRE(package.ok());
    const auto files = generate_sdk_files(package);
    REQUIRE(find_file(files, "interfaces/example_sdk_nested_simulation_input_v1.json") != nullptr);
    const auto* editor =
        find_file(files, "editor/payloads/example_sdk_nested_simulation_input_v1.json");
    REQUIRE(editor != nullptr);
    const auto editor_json = nlohmann::json::parse(editor->content);
    REQUIRE(editor_json.at("groups").at(0).at("path") == "environment");
    REQUIRE(editor_json.at("groups").at(0).at("editor").at("expansion") == "expanded");
    const auto* sample_file = find_file(files, "samples/input.json");
    REQUIRE(sample_file != nullptr);
    const auto sample_json = nlohmann::json::parse(sample_file->content);
    REQUIRE(sample_json.at("environment").is_object());
    REQUIRE(sample_json.at("environment").contains("model"));
    REQUIRE(sample_json.at("environment").contains("depths"));
    REQUIRE_FALSE(sample_json.contains("environment.model"));
}

TEST_CASE("SDK Toolchain: worker context reads verified shared artifacts",
          "[unit][plugin][sdk][toolchain][artifact]") {
    artifact::SharedArtifactStore store({1024, 1024, 1024}, 9);
    artifact::SharedArtifactAllocationRequest request;
    request.run_id = "sdk.read";
    request.node_id = "consumer";
    request.artifact_id = "field";
    request.schema_id = "example.field.v1";
    request.media_type = "application/octet-stream";
    request.bytes = 4;
    request.dtype = "u8";
    request.shape = {4};

    auto allocation = store.allocate(request);
    REQUIRE(allocation.ok());
    auto mapping = store.map_for_write(allocation.value().lease_id);
    REQUIRE(mapping.ok());
    const std::vector<std::uint8_t> expected{1, 2, 3, 4};
    std::copy(expected.begin(), expected.end(), mapping.value().data());
    hashing::HashBuilder hash;
    hash.update(expected.data(), expected.size());
    const auto digest = "openocean-hash256:" + hash.finalize().to_hex();
    REQUIRE(store.commit({allocation.value().lease_id, digest, expected.size()}).ok());
    auto descriptor = store.descriptor_for_lease(allocation.value().lease_id);
    REQUIRE(descriptor.ok());

    WorkerInvocationContext context;
    auto read = context.read_artifact(descriptor.value(), 4);
    REQUIRE(read.ok());
    REQUIRE(read.value() == expected);

    auto tampered = descriptor.value();
    tampered.artifact.digest = "openocean-hash256:" + std::string(hashing::Digest::kSize * 2U, '0');
    REQUIRE(context.read_artifact(tampered, 4).is_error());
    REQUIRE(context.read_artifact(descriptor.value(), 3).is_error());
    auto legacy = descriptor.value();
    legacy.transport.attributes.erase("layout_version");
    REQUIRE(context.read_artifact(legacy, 4).is_error());
    auto wrong_generation = descriptor.value();
    wrong_generation.transport.attributes["generation"] = "10";
    REQUIRE(context.read_artifact(wrong_generation, 4).is_error());
}

TEST_CASE("SDK Toolchain: opaque JSON and artifact payload modes keep complex objects simple",
          "[unit][plugin][sdk][toolchain][opaque]") {
    auto opaque = opaque_json_payload("example.sdk.opaque_payload.v1", "1", "plugin_payload",
                                      "The plugin owns this nested object.");
    REQUIRE(opaque.fields.size() == 1);
    REQUIRE(opaque.fields.front().id == "plugin_payload");
    REQUIRE(opaque.fields.front().type == contracts::PayloadValueType::kJson);
    REQUIRE(opaque.fields.front().semantic_tags.front() ==
            "openocean.sdk.payload_mode:opaque_json");

    auto artifact = artifact_payload("example.sdk.result_artifact.v1", "1", "result_data",
                                     "Large result artifact.");
    REQUIRE(artifact.fields.size() == 1);
    REQUIRE(artifact.fields.front().type == contracts::PayloadValueType::kArtifactRef);
    REQUIRE(artifact.fields.front().semantic_tags.front() == "openocean.sdk.payload_mode:artifact");

    auto package = interface_bind("openocean.example.opaque_modes", "Opaque Modes Example", "1.0.0")
                       .opaque_json_payload("example.sdk.opaque_payload.v1", "1", "plugin_payload",
                                            "The plugin owns this nested object.")
                       .artifact_payload("example.sdk.result_artifact.v1", "1", "result_data",
                                         "Large result artifact.")
                       .node(SdkNodeBuilder("Example.Opaque.Modes", "Opaque Modes")
                                 .input_schema("example.sdk.opaque_payload.v1")
                                 .output_schema("example.sdk.result_artifact.v1")
                                 .build())
                       .executor_kind(SdkExecutorKind::kCommandExecutable)
                       .command_entrypoint("${OPAQUE_TOOL}")
                       .build_package();
    REQUIRE(package.ok());

    TempRoot temp;
    auto built = build_apkg_package(package, temp.path / "opaque-modes.apkg");
    REQUIRE(built.ok());
    const auto metadata =
        nlohmann::json::parse(find_file(built.value().files, "package.json")->content);
    REQUIRE(metadata.at("interfaces").size() == 2);
}

TEST_CASE("SDK Toolchain: interface_bind emits process worker shared artifact capability",
          "[unit][plugin][sdk][toolchain][process]") {
    auto package =
        interface_bind("openocean.example.shared_worker", "Shared Worker Example", "1.0.0")
            .abi_version("m20-sdk")
            .runtime_requirement(RuntimeRequirement{"openocean.runtime", ">=0.20"})
            .payload(toolchain_payload())
            .node(toolchain_node())
            .executor_kind(SdkExecutorKind::kProcessWorker)
            .command_entrypoint("${SHARED_WORKER}")
            .shared_artifact_capability(true)
            .build_package();

    REQUIRE(package.ok());
    auto process_descriptor =
        std::find_if(package.stubs.descriptors.begin(), package.stubs.descriptors.end(),
                     [](const auto& descriptor) {
                         return descriptor.target == PluginStubTarget::kProcessWorker;
                     });
    REQUIRE(process_descriptor != package.stubs.descriptors.end());
    REQUIRE(process_descriptor->protocol == "openocean.process_worker.v3");
    REQUIRE(process_descriptor->transport == "process_pool");
    REQUIRE(process_descriptor->requires_shared_artifacts);

    const auto body = plugin_stub_body(*process_descriptor).value();
    REQUIRE(body.at("capabilities").at("shared_artifacts") == true);
    REQUIRE(body.at("capabilities").at("artifact_transports").at(0) == "shared_memory");
    REQUIRE(body.at("capabilities").at("shared_artifact_layouts") ==
            nlohmann::json::array({"openocean.shared.v2"}));
    const auto file_only =
        build_process_worker_stub_descriptor(package.spec, toolchain_node(), "${WORKER}", false);
    REQUIRE(plugin_stub_body(file_only)
                .value()
                .at("capabilities")
                .at("shared_artifact_layouts")
                .empty());

    const auto files = generate_sdk_files(package);
    REQUIRE(validate_generated_files(files).ok());
    REQUIRE(find_file(files, GeneratedFileKind::kProcessWorkerStub) != nullptr);

    TempRoot temp;
    auto built = build_apkg_package(package, temp.path / "shared-worker.apkg");
    REQUIRE(built.ok());
    const auto metadata =
        nlohmann::json::parse(find_file(built.value().files, "package.json")->content);
    REQUIRE(metadata.at("capabilities").at("process_worker") == true);
    REQUIRE(metadata.at("capabilities").at("shared_artifacts") == true);
    REQUIRE(metadata.at("stable_abi_version") == wire::kStableAbiVersion);
    REQUIRE(metadata.at("payload_encoding") == wire::kStablePayloadEncoding);
    REQUIRE(metadata.at("interfaces").size() == 1);
    REQUIRE(metadata.at("interfaces").at(0).at("schema_id") == "example.sdk.sum_request.v1");
}

TEST_CASE("SDK Toolchain: generated process stub paths stay bounded",
          "[unit][plugin][sdk][toolchain][process][windows_path]") {
    auto node = toolchain_node();
    node.id = "OOB.ShdWriter";

    auto package = interface_bind("openocean.demo.oob_shd_writer", "OOB SHD Writer", "1.0.0")
                       .payload(toolchain_payload())
                       .node(std::move(node))
                       .executor_kind(SdkExecutorKind::kProcessWorker)
                       .command_entrypoint("${OOB_SHD_WRITER}")
                       .build_package();
    REQUIRE(package.ok());

    const auto files = generate_sdk_files(package);
    const auto* process_stub = find_file(files, GeneratedFileKind::kProcessWorkerStub);
    REQUIRE(process_stub != nullptr);
    REQUIRE(process_stub->relative_path.generic_string().size() <= 64U);

    const auto descriptor = nlohmann::json::parse(process_stub->content);
    REQUIRE(descriptor.at("plugin_id") == "openocean.demo.oob_shd_writer");
    REQUIRE(descriptor.at("manifest_node_id") == "OOB.ShdWriter");
}

TEST_CASE("SDK Toolchain: CoreChain package declares a digested certification fault fixture",
          "[unit][plugin][sdk][certification]") {
    TempRoot temp;
    const auto worker = temp.path / "CoreChainWorker.exe";
    write_text(worker, std::string("MZ\0worker", 9));

    auto package = build_core_chain_process_worker_package(worker.string());
    REQUIRE(package.ok());
    REQUIRE(package.certification_fault_fixture.has_value());
    REQUIRE(package.certification_fault_fixture->format == kCertificationFaultFixtureFormat);
    REQUIRE(package.certification_fault_fixture->format_version ==
            kCertificationFaultFixtureVersion);

    const auto files = generate_sdk_files(package);
    const auto* fixture_file = find_file(files, std::string(kCertificationFaultFixturePath));
    REQUIRE(fixture_file != nullptr);

    const auto fixture = nlohmann::ordered_json::parse(fixture_file->content);
    REQUIRE(fixture.at("format") == kCertificationFaultFixtureFormat);
    REQUIRE(fixture.at("format_version") == kCertificationFaultFixtureVersion);
    REQUIRE(fixture.at("cases").size() == 5);
    REQUIRE(fixture.at("cases").at(0).at("kind") == "worker_crash");
    REQUIRE(fixture.at("cases").at(1).at("kind") == "run_timeout");
    REQUIRE(fixture.at("cases").at(2).at("kind") == "malformed_json");
    REQUIRE(fixture.at("cases").at(3).at("kind") == "request_id_mismatch");
    REQUIRE(fixture.at("cases").at(4).at("kind") == "output_limit");

    auto built = build_apkg_package(package, temp.path / "core-chain-faults.apkg");
    REQUIRE(built.ok());
    REQUIRE(built.value().file_digests.contains(std::string(kCertificationFaultFixturePath)));

    const auto metadata =
        nlohmann::ordered_json::parse(find_file(built.value().files, "package.json")->content);
    REQUIRE(metadata.at("certification").at("fault_fixture_path") ==
            kCertificationFaultFixturePath);
    REQUIRE(metadata.at("certification").at("fault_fixture_version") ==
            kCertificationFaultFixtureVersion);

    const auto inspected = inspect_apkg_package(built.value().package_root);
    REQUIRE(inspected.ok());
}

TEST_CASE("SDK Toolchain: certification fault fixture parser rejects malformed field types",
          "[unit][plugin][sdk][certification][defensive]") {
    const auto malformed = certification_fault_fixture_from_json(R"({
        "format":"openocean.apkg.certification_fault_fixture",
        "format_version":"one",
        "healthy_payload":{},
        "cases":[{"id":"crash","kind":"worker_crash","payload":{},
                   "timeout_ms":1000,"max_message_bytes":1024}]
    })");
    REQUIRE(malformed.is_error());
    REQUIRE(malformed.status().field_path() == "certification_fault_fixture");

    const auto non_object_case = certification_fault_fixture_from_json(R"({
        "format":"openocean.apkg.certification_fault_fixture",
        "format_version":1,
        "healthy_payload":{},
        "cases":[false]
    })");
    REQUIRE(non_object_case.is_error());
}

TEST_CASE("SDK Toolchain: validation rejects unsafe declarations and files",
          "[unit][plugin][sdk][toolchain][defensive]") {
    auto invalid_package = interface_bind("openocean.invalid.sdk", "Invalid SDK", "1.0.0")
                               .payload(toolchain_payload())
                               .node(toolchain_node())
                               .executor_kind(SdkExecutorKind::kUnknown)
                               .build_package();
    REQUIRE_FALSE(invalid_package.ok());
    REQUIRE(has_code(invalid_package.stubs.validation, "OO-SDK-BIND-001"));

    auto invalid_shared = interface_bind("openocean.invalid.shared", "Invalid Shared SDK", "1.0.0")
                              .payload(toolchain_payload())
                              .node(toolchain_node())
                              .executor_kind(SdkExecutorKind::kCommandExecutable)
                              .shared_artifact_capability(true)
                              .build_package();
    REQUIRE_FALSE(invalid_shared.ok());
    REQUIRE(has_code(invalid_shared.stubs.validation, "OO-SDK-BIND-003"));

    SdkLogOptions invalid_log;
    invalid_log.enabled = true;
    invalid_log.minimum_level = SdkLogLevel::kUnknown;
    invalid_log.max_bytes_per_run = 0;
    invalid_log.relative_log_path = "../escape.log";
    auto invalid_log_package = interface_bind("openocean.invalid.log", "Invalid Log SDK", "1.0.0")
                                   .payload(toolchain_payload())
                                   .node(toolchain_node())
                                   .executor_kind(SdkExecutorKind::kCommandExecutable)
                                   .command_entrypoint("${LOG_TOOL}")
                                   .sdk_log(invalid_log)
                                   .build_package();
    REQUIRE_FALSE(invalid_log_package.ok());
    REQUIRE(has_code(invalid_log_package.stubs.validation, "OO-SDK-LOG-001"));
    REQUIRE(has_code(invalid_log_package.stubs.validation, "OO-SDK-LOG-002"));
    REQUIRE(has_code(invalid_log_package.stubs.validation, "OO-SDK-LOG-003"));

    std::vector<GeneratedFile> files{
        GeneratedFile{GeneratedFileKind::kManifestJson, "../manifest.json", "{}"},
        GeneratedFile{GeneratedFileKind::kManifestJson, "safe.json", "{}"},
        GeneratedFile{GeneratedFileKind::kSchemaJson, "safe.json", "{}"},
        GeneratedFile{GeneratedFileKind::kCppStub, "nul.hpp", std::string("abc\0def", 7)},
    };
    const auto result = validate_generated_files(files);
    REQUIRE_FALSE(result.ok());
    REQUIRE(has_code(result, "OO-SDK-FILE-003"));
    REQUIRE(has_code(result, "OO-SDK-FILE-004"));
    REQUIRE(has_code(result, "OO-SDK-FILE-005"));
}

TEST_CASE("SDK Toolchain: apkg roundtrip installs into registry generation",
          "[unit][plugin][sdk][toolchain][installer]") {
    TempRoot temp;
    auto package = build_arithmetic_example_plugin_package();
    REQUIRE(package.ok());

    const auto first_root = temp.path / "arithmetic-0.14.5.apkg";
    auto built = build_apkg_package(package, first_root);
    REQUIRE(built.ok());
    REQUIRE(std::filesystem::is_regular_file(first_root / "package.json"));
    REQUIRE(std::filesystem::is_regular_file(first_root / "digests.json"));

    auto inspected = inspect_apkg_package(first_root);
    REQUIRE(inspected.ok());
    REQUIRE(inspected.value().package_digest == built.value().package_digest);
    REQUIRE(inspected.value().manifest.plugin_id == std::string(kArithmeticExamplePluginId));

    HotReloadManager reloads;
    PluginInstallOptions install_options;
    install_options.plugin_store_root = temp.path / "store";
    install_options.hot_reload = &reloads;

    auto installed = install_apkg_package(first_root, install_options);
    REQUIRE(installed.ok());
    REQUIRE(installed.value().generation == 1);
    REQUIRE(std::filesystem::is_regular_file(installed.value().install_root / "manifest.json"));
    REQUIRE(std::filesystem::is_regular_file(installed.value().install_root /
                                             "interfaces/example_arithmetic_sum_request_v1.json"));
    REQUIRE(std::filesystem::is_regular_file(install_options.plugin_store_root / "registry.json"));
    {
        std::ifstream registry_file(install_options.plugin_store_root / "registry.json");
        REQUIRE(registry_file.is_open());
        const auto registry_json = nlohmann::json::parse(registry_file);
        REQUIRE(registry_json.at("packages").at(0).at("stable_abi_version") ==
                wire::kStableAbiVersion);
        REQUIRE(registry_json.at("packages").at(0).at("payload_encoding") ==
                wire::kStablePayloadEncoding);
        REQUIRE(registry_json.at("packages").at(0).at("interfaces").size() == 2);
    }
    REQUIRE(reloads.acquire_generation()->find_manifest(
                kArithmeticExamplePluginId, kArithmeticExamplePluginVersion) != nullptr);

    auto duplicate = install_apkg_package(first_root, install_options);
    REQUIRE(duplicate.is_error());
    REQUIRE(duplicate.status().code() == ErrorCode::kPluginVersionMismatch);

    auto next_spec = package.spec;
    next_spec.version = "0.14.6";
    auto second_package = build_sdk_package_from_spec(next_spec);
    const auto second_root = temp.path / "arithmetic-0.14.6.apkg";
    auto second_built = build_apkg_package(second_package, second_root);
    REQUIRE(second_built.ok());
    auto second_installed = install_apkg_package(second_root, install_options);
    REQUIRE(second_installed.ok());
    REQUIRE(second_installed.value().generation == 2);
    REQUIRE(reloads.acquire_generation()->find_manifest(kArithmeticExamplePluginId, "0.14.5") !=
            nullptr);
    REQUIRE(reloads.acquire_generation()->find_manifest(kArithmeticExamplePluginId, "0.14.6") !=
            nullptr);

    runtime::NodeExecutorRegistry registry;
    REQUIRE(install_arithmetic_example_executor(registry).ok());
    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    auto plan = arithmetic_example_execution_plan("sdk_sum");
    runtime::RunContext ctx("sdk-toolchain-smoke", "SDK toolchain smoke");
    ctx.put_data("sdk_sum", std::string(kArithmeticInputPinId),
                 std::string(kArithmeticRequestSchemaId), std::string(kArithmeticRequestTypeId),
                 arithmetic_example_input_payload(1.0, 1.0));
    const auto run = executor.execute(plan, ctx);
    REQUIRE(run.all_succeeded);
}

TEST_CASE("SDK Toolchain: compressed apkg v2 roundtrip installs atomically",
          "[unit][plugin][sdk][toolchain][archive]") {
    TempRoot temp;
    const auto directory = temp.path / "source.apkg";
    const auto archive = temp.path / "arithmetic.apkg";
    REQUIRE(build_apkg_package(build_arithmetic_example_plugin_package(), directory).ok());

    auto packed = pack_apkg_archive(directory, archive);
    REQUIRE(packed.ok());
    REQUIRE(std::filesystem::is_regular_file(archive));
    REQUIRE_FALSE(std::filesystem::is_directory(archive));

    auto inspected = inspect_apkg_package(archive);
    REQUIRE(inspected.ok());
    REQUIRE(inspected.value().package_digest == packed.value().package_digest);

    PluginInstallOptions options;
    options.plugin_store_root = temp.path / "store";
    auto installed = install_apkg_package(archive, options);
    REQUIRE(installed.ok());
    REQUIRE(std::filesystem::is_regular_file(installed.value().install_root / "package.json"));
    REQUIRE_FALSE(std::filesystem::exists(options.plugin_store_root / ".staging"));
}

TEST_CASE("SDK Toolchain: inspector rejects corrupted or malicious packages",
          "[unit][plugin][sdk][toolchain][defensive]") {
    TempRoot temp;
    auto built =
        build_apkg_package(build_arithmetic_example_plugin_package(), temp.path / "corrupt.apkg");
    REQUIRE(built.ok());

    write_text(temp.path / "corrupt.apkg" / "manifest.json", R"({"plugin_id":"tampered"})");
    auto corrupt = inspect_apkg_package(temp.path / "corrupt.apkg");
    REQUIRE(corrupt.is_error());
    REQUIRE(corrupt.status().code() == ErrorCode::kCacheCorrupt);

    const auto malicious_root = temp.path / "malicious.apkg";
    write_text(malicious_root / "package.json", R"({"format":"openocean.apkg.directory.v1"})");
    write_text(malicious_root / "manifest.json",
               build_arithmetic_example_plugin_package().manifest().to_json());
    write_text(
        malicious_root / "digests.json",
        R"({"format":"openocean.apkg.digests.v1","package_digest":"x","files":{"../evil":"x"}})");
    auto malicious = inspect_apkg_package(malicious_root);
    REQUIRE(malicious.is_error());
    REQUIRE(malicious.status().code() == ErrorCode::kInvalidArgument);
}

TEST_CASE("SDK Toolchain: inspector validates stable ABI and interface metadata",
          "[unit][plugin][sdk][toolchain][defensive]") {
    TempRoot temp;
    auto package = build_arithmetic_example_plugin_package();
    auto built = build_apkg_package(package, temp.path / "abi.apkg");
    REQUIRE(built.ok());
    const auto root = temp.path / "abi.apkg";

    auto missing_root = inspect_apkg_package(temp.path / "missing.apkg");
    REQUIRE(missing_root.is_error());
    REQUIRE(missing_root.status().code() == ErrorCode::kFileNotFound);

    SECTION("unsupported stable ABI") {
        auto metadata =
            nlohmann::json::parse(find_file(built.value().files, "package.json")->content);
        metadata["stable_abi_version"] = "openocean.stable_abi.v0";
        rewrite_packaged_file(root, "package.json", metadata.dump());

        auto inspected = inspect_apkg_package(root);
        REQUIRE(inspected.is_error());
        REQUIRE(inspected.status().code() == ErrorCode::kPluginVersionMismatch);
        REQUIRE(inspected.status().field_path() == "package.json.stable_abi_version");
    }

    SECTION("missing interfaces") {
        auto metadata =
            nlohmann::json::parse(find_file(built.value().files, "package.json")->content);
        metadata["interfaces"] = nlohmann::json::array();
        rewrite_packaged_file(root, "package.json", metadata.dump());

        auto inspected = inspect_apkg_package(root);
        REQUIRE(inspected.is_error());
        REQUIRE(inspected.status().code() == ErrorCode::kFieldMissing);
        REQUIRE(inspected.status().field_path() == "package.json.interfaces");
    }

    SECTION("interface entry is not an object") {
        auto metadata =
            nlohmann::json::parse(find_file(built.value().files, "package.json")->content);
        metadata["interfaces"] = nlohmann::json::array({"bad"});
        rewrite_packaged_file(root, "package.json", metadata.dump());

        auto inspected = inspect_apkg_package(root);
        REQUIRE(inspected.is_error());
        REQUIRE(inspected.status().code() == ErrorCode::kTypeMismatch);
        REQUIRE(inspected.status().field_path() == "package.json.interfaces[0]");
    }

    SECTION("interface entry is incomplete") {
        auto metadata =
            nlohmann::json::parse(find_file(built.value().files, "package.json")->content);
        metadata["interfaces"] =
            nlohmann::json::array({nlohmann::json::object({{"path", "interfaces/x.json"}})});
        rewrite_packaged_file(root, "package.json", metadata.dump());

        auto inspected = inspect_apkg_package(root);
        REQUIRE(inspected.is_error());
        REQUIRE(inspected.status().code() == ErrorCode::kFieldMissing);
        REQUIRE(inspected.status().field_path() == "package.json.interfaces[0]");
    }

    SECTION("interface path is not covered by digests") {
        auto metadata =
            nlohmann::json::parse(find_file(built.value().files, "package.json")->content);
        auto entry = metadata.at("interfaces").at(0);
        entry["path"] = "interfaces/missing.json";
        metadata["interfaces"] = nlohmann::json::array({entry});
        rewrite_packaged_file(root, "package.json", metadata.dump());

        auto inspected = inspect_apkg_package(root);
        REQUIRE(inspected.is_error());
        REQUIRE(inspected.status().code() == ErrorCode::kInvalidArgument);
        REQUIRE(inspected.status().field_path() == "package.json.interfaces[0].path");
    }

    SECTION("interface file does not match package index") {
        auto metadata =
            nlohmann::json::parse(find_file(built.value().files, "package.json")->content);
        const auto interface_path = metadata.at("interfaces").at(0).at("path").get<std::string>();
        auto interface_json =
            nlohmann::json::parse(find_file(built.value().files, interface_path)->content);
        interface_json["interface_hash"] = "xxh256:0000";
        rewrite_packaged_file(root, interface_path, interface_json.dump());

        auto inspected = inspect_apkg_package(root);
        REQUIRE(inspected.is_error());
        REQUIRE(inspected.status().code() == ErrorCode::kPluginVersionMismatch);
        REQUIRE(inspected.status().field_path() == "package.json.interfaces[0]");
    }
}

TEST_CASE("SDK Toolchain: installer validates store options and replacement policy",
          "[unit][plugin][sdk][toolchain][installer][defensive]") {
    TempRoot temp;
    auto package = build_arithmetic_example_plugin_package();
    auto built = build_apkg_package(package, temp.path / "replace.apkg");
    REQUIRE(built.ok());

    PluginInstallOptions missing_store;
    auto missing = install_apkg_package(temp.path / "replace.apkg", missing_store);
    REQUIRE(missing.is_error());
    REQUIRE(missing.status().code() == ErrorCode::kInvalidArgument);
    REQUIRE(missing.status().field_path() == "plugin_store_root");

    PluginInstallOptions options;
    options.plugin_store_root = temp.path / "store";
    auto first = install_apkg_package(temp.path / "replace.apkg", options);
    REQUIRE(first.ok());

    options.mode = PluginInstallMode::kEnsureExisting;
    auto ensured = install_apkg_package(temp.path / "replace.apkg", options);
    REQUIRE(ensured.ok());
    REQUIRE(ensured.value().already_installed);
    REQUIRE(ensured.value().generation == first.value().generation);
    REQUIRE(ensured.value().package_digest == first.value().package_digest);

    auto conflicting_package = package;
    conflicting_package.license_text += "different immutable package\n";
    auto conflicting = build_apkg_package(conflicting_package, temp.path / "replace-conflict.apkg");
    REQUIRE(conflicting.ok());
    auto conflict = install_apkg_package(temp.path / "replace-conflict.apkg", options);
    REQUIRE(conflict.is_error());
    REQUIRE(conflict.status().code() == ErrorCode::kPluginVersionMismatch);

    options.mode = PluginInstallMode::kReplaceExisting;
    auto replacement = install_apkg_package(temp.path / "replace.apkg", options);
    REQUIRE(replacement.ok());
    REQUIRE(replacement.value().install_root == first.value().install_root);
    REQUIRE(replacement.value().generation > first.value().generation);
    REQUIRE_FALSE(std::filesystem::exists(options.plugin_store_root / ".staging"));

    {
        std::ifstream registry_file(options.plugin_store_root / "registry.json");
        REQUIRE(registry_file.is_open());
        const auto registry = nlohmann::json::parse(registry_file);
        REQUIRE(registry.at("packages").size() == 1);
        REQUIRE(registry.at("packages").at(0).at("plugin_id") ==
                replacement.value().manifest.plugin_id);
        REQUIRE(registry.at("packages").at(0).at("package_digest") ==
                replacement.value().package_digest);
        REQUIRE(registry.at("generation") == replacement.value().generation);
        REQUIRE(registry.at("packages").at(0).at("generation") == replacement.value().generation);
    }

    auto removed = uninstall_apkg_package(replacement.value().manifest.plugin_id,
                                          replacement.value().manifest.version, options);
    const auto removal_message = removed.is_error() ? removed.status().message() : std::string{};
    INFO(removal_message);
    REQUIRE(removed.ok());
    REQUIRE(removed.value().generation > replacement.value().generation);
    REQUIRE(removed.value().former_install_root == replacement.value().install_root);
    REQUIRE_FALSE(std::filesystem::exists(replacement.value().install_root));
    REQUIRE_FALSE(std::filesystem::exists(options.plugin_store_root / ".staging"));

    std::ifstream empty_registry_file(options.plugin_store_root / "registry.json");
    REQUIRE(empty_registry_file.is_open());
    const auto empty_registry = nlohmann::json::parse(empty_registry_file);
    REQUIRE(empty_registry.at("packages").empty());
    REQUIRE(empty_registry.at("generation") == removed.value().generation);

    auto missing_remove = uninstall_apkg_package(replacement.value().manifest.plugin_id,
                                                 replacement.value().manifest.version, options);
    REQUIRE(missing_remove.is_error());
    REQUIRE(missing_remove.status().code() == ErrorCode::kPluginNotFound);
}

TEST_CASE("SDK Toolchain: installer canonicalizes relative plugin store paths",
          "[unit][plugin][sdk][toolchain][installer][paths]") {
    TempRoot temp;
    auto package = build_arithmetic_example_plugin_package();
    auto built = build_apkg_package(package, temp.path / "relative-store.apkg");
    REQUIRE(built.ok());

    const auto relative_store = std::filesystem::path("relative-plugin-store");
    REQUIRE(relative_store.is_relative());
    REQUIRE_FALSE(relative_store.empty());
    std::error_code ec;
    std::filesystem::remove_all(relative_store, ec);
    REQUIRE_FALSE(ec);

    PluginInstallOptions options;
    options.plugin_store_root = relative_store;
    auto installed = install_apkg_package(temp.path / "relative-store.apkg", options);
    INFO("message=" << (installed.is_error() ? installed.status().message() : ""));
    INFO("field_path=" << (installed.is_error() ? installed.status().field_path() : ""));
    INFO("suggestion=" << (installed.is_error() ? installed.status().suggestion() : ""));
    REQUIRE(installed.ok());
    REQUIRE(installed.value().install_root.is_absolute());

    {
        std::ifstream registry_file(installed.value().install_root.parent_path().parent_path() /
                                    "registry.json");
        REQUIRE(registry_file.is_open());
        const auto registry = nlohmann::json::parse(registry_file);
        const auto registered_root = std::filesystem::path(
            registry.at("packages").at(0).at("install_root").get<std::string>());
        REQUIRE(registered_root.is_absolute());
        REQUIRE(registered_root.lexically_normal() ==
                installed.value().install_root.lexically_normal());
    }

    auto removed = uninstall_apkg_package(installed.value().manifest.plugin_id,
                                          installed.value().manifest.version, options);
    INFO((removed.is_error() ? removed.status().message() : std::string{}));
    REQUIRE(removed.ok());
    REQUIRE_FALSE(std::filesystem::exists(installed.value().install_root));
    std::filesystem::remove_all(relative_store, ec);
    REQUIRE_FALSE(ec);
}

#ifdef _WIN32
TEST_CASE("SDK Toolchain: compressed packages install under Unicode Windows paths",
          "[unit][plugin][sdk][toolchain][installer][paths][unicode]") {
    TempRoot temp;
    const auto unicode_root = temp.path / std::filesystem::path(L"\u4fbf\u643a \u9a8c\u6536");
    std::filesystem::create_directories(unicode_root);

    auto package = build_arithmetic_example_plugin_package();
    const auto directory_package = temp.path / "unicode-source.apkg";
    auto built = build_apkg_package(package, directory_package);
    REQUIRE(built.ok());

    const auto archive_path = unicode_root / "unicode-package.apkg";
    auto packed = pack_apkg_archive(directory_package, archive_path);
    INFO((packed.is_error() ? packed.status().message() : std::string{}));
    REQUIRE(packed.ok());

    PluginInstallOptions options;
    options.plugin_store_root = unicode_root / std::filesystem::path(L"\u63d2\u4ef6 store");
    auto installed = install_apkg_package(archive_path, options);
    INFO((installed.is_error() ? installed.status().message() : std::string{}));
    REQUIRE(installed.ok());
    REQUIRE(std::filesystem::is_directory(installed.value().install_root));

    std::ifstream registry_file(options.plugin_store_root / "registry.json");
    REQUIRE(registry_file.is_open());
    const auto registry = nlohmann::json::parse(registry_file);
    REQUIRE(registry["packages"].size() == 1);
    const auto persisted_text = registry["packages"][0]["install_root"].get<std::string>();
    std::u8string persisted_utf8;
    persisted_utf8.reserve(persisted_text.size());
    for (const auto byte : persisted_text) {
        persisted_utf8.push_back(static_cast<char8_t>(byte));
    }
    const auto persisted_root = std::filesystem::path(persisted_utf8);
    REQUIRE(persisted_root == installed.value().install_root);

    auto entries = list_installed_plugins(options.plugin_store_root);
    INFO((entries.is_error() ? entries.status().message() : std::string{}));
    REQUIRE(entries.ok());
    REQUIRE(entries.value().size() == 1);
    REQUIRE(entries.value().front().install_root == installed.value().install_root);
}
#endif

TEST_CASE("canonical plugin package spec preserves node roles and adapter contracts",
          "[unit][plugin][sdk][package-spec]") {
    auto request = SdkPayloadBuilder("demo.request.v1", "1")
                       .field("frequency", contracts::PayloadValueType::kFloat64, true, 1)
                       .build();
    auto result = artifact_payload("demo.result.v1", "1", "artifact");
    auto generic = artifact_payload("openocean.artifact_ref.v1", "1", "artifact");
    auto algorithm = SdkNodeBuilder("Demo.Algorithm", "Demo Algorithm")
                         .input_schema(request.schema_id)
                         .output_schema(result.schema_id)
                         .build();
    auto adapter = SdkNodeBuilder("Demo.Adapter", "Demo Adapter")
                       .input_schema(result.schema_id)
                       .output_schema("openocean.artifact_ref.v1")
                       .build();
    CertificationFaultFixture certification;
    certification.healthy_payload_json = R"({"frequency":50.0})";
    certification.cases = {
        CertificationFaultCase{"invalid-payload", CertificationFaultKind::kMalformedJson, "{}",
                               1000, 1024U},
    };

    auto spec = interface_bind("openocean.demo.package", "Demo Package", "1.0.0")
                    .abi_version("openocean-stable-abi-v1")
                    .payload(request)
                    .payload(result)
                    .payload(generic)
                    .node(algorithm)
                    .node(adapter)
                    .license_text("Demo license\n")
                    .node_role("Demo.Algorithm", PluginNodeRole::kAlgorithm)
                    .node_activation_mode("Demo.Algorithm", PluginNodeActivationMode::kExecAction)
                    .exec_outcome("Demo.Algorithm", "timed_out", "Timed Out",
                                  blueprint::ExecOutcomeClass::kFailure, false)
                    .adapter_contract("Demo.Adapter",
                                      AdapterContract{"demo.result.v1", "openocean.artifact_ref.v1",
                                                      true, true, false, false})
                    .node_activation_mode("Demo.Adapter", PluginNodeActivationMode::kPureData)
                    .native_worker({}, "runtime/demo_worker.exe")
                    .certification_fault_fixture(std::move(certification))
                    .build_package_spec();

    const auto validation = validate_plugin_package_spec(spec);
    REQUIRE(validation.ok());
    const auto text = plugin_package_spec_to_json(spec).dump();
    auto parsed = plugin_package_spec_from_json(text);
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value().format == "openocean.plugin_package_spec.v1");
    REQUIRE(parsed.value().nodes.size() == 2);
    REQUIRE(parsed.value().nodes[0].role == PluginNodeRole::kAlgorithm);
    REQUIRE(parsed.value().nodes[0].activation_mode == PluginNodeActivationMode::kExecAction);
    REQUIRE(parsed.value().nodes[0].exec_outcomes.size() == 3);
    CHECK(parsed.value().nodes[0].exec_outcomes[0].outcome_id == "done");
    CHECK(parsed.value().nodes[0].exec_outcomes[0].outcome_class ==
          blueprint::ExecOutcomeClass::kSuccess);
    CHECK(parsed.value().nodes[0].exec_outcomes[1].outcome_id == "failed");
    CHECK(parsed.value().nodes[0].exec_outcomes[1].outcome_class ==
          blueprint::ExecOutcomeClass::kFailure);
    CHECK(parsed.value().nodes[0].exec_outcomes[2].outcome_id == "timed_out");
    REQUIRE(parsed.value().nodes[1].role == PluginNodeRole::kAdapter);
    REQUIRE(parsed.value().nodes[1].activation_mode == PluginNodeActivationMode::kPureData);
    REQUIRE(parsed.value().nodes[1].adapter.has_value());
    REQUIRE(parsed.value().nodes[1].adapter->source_schema_id == "demo.result.v1");
    REQUIRE(parsed.value().plugin.certification_fault_fixture.has_value());
    REQUIRE(parsed.value().plugin.certification_fault_fixture->cases.size() == 1);
    REQUIRE(parsed.value().plugin.certification_fault_fixture->cases[0].id == "invalid-payload");
    REQUIRE(plugin_package_spec_to_json(parsed.value()).dump() == text);
}

TEST_CASE("canonical package spec rejects executable script escape hatches",
          "[unit][plugin][sdk][package-spec][defensive]") {
    PluginPackageSpec spec;
    spec.plugin = build_arithmetic_example_plugin_package();
    spec.execution.kind = PackageExecutionKind::kGenericCli;
    spec.execution.entrypoint = "runtime/tool.exe";
    spec.execution.cli.argv_template = {"--input", "{payload.value}"};
    spec.execution.cli.wrapper_script = "powershell -File unsafe.ps1";
    spec.nodes.push_back(PackageNodeContract{std::string(kArithmeticExampleNodeId),
                                             PluginNodeRole::kAlgorithm, std::nullopt});

    const auto validation = validate_plugin_package_spec(spec);
    REQUIRE_FALSE(validation.ok());
    REQUIRE(has_code(validation, "package_spec.cli_script_forbidden"));

    spec.execution.cli.wrapper_script.clear();
    spec.nodes.front().role = PluginNodeRole::kAdapter;
    spec.nodes.front().adapter = AdapterContract{};
    const auto adapter_validation = validate_plugin_package_spec(spec);
    REQUIRE_FALSE(adapter_validation.ok());
    REQUIRE(has_code(adapter_validation, "package_spec.adapter_schema"));
}

TEST_CASE("canonical package spec rejects missing or terminal failure outcomes",
          "[unit][plugin][sdk][package-spec][outcome][defensive]") {
    PluginPackageSpec spec;
    spec.plugin = build_arithmetic_example_plugin_package();
    spec.nodes.push_back(PackageNodeContract{std::string(kArithmeticExampleNodeId),
                                             PluginNodeRole::kAlgorithm, std::nullopt,
                                             PluginNodeActivationMode::kExecAction});

    spec.nodes.front().exec_outcomes.clear();
    auto validation = validate_plugin_package_spec(spec);
    REQUIRE_FALSE(validation.ok());
    REQUIRE(has_code(validation, "package_spec.base_exec_outcomes"));

    spec.nodes.front().exec_outcomes = {
        PluginExecOutcomeContract{"done", "Done", blueprint::ExecOutcomeClass::kSuccess, true},
        PluginExecOutcomeContract{"failed", "Failed", blueprint::ExecOutcomeClass::kFailure, true},
    };
    validation = validate_plugin_package_spec(spec);
    REQUIRE_FALSE(validation.ok());
    REQUIRE(has_code(validation, "package_spec.failure_outcome_terminal"));
    REQUIRE(has_code(validation, "package_spec.base_exec_outcomes"));
}

TEST_CASE("SDK preserves execution classes independently of outcome names",
          "[unit][plugin][sdk][package-spec][outcome]") {
    auto spec = interface_bind("openocean.example.typed_outcomes", "Typed Outcomes", "1.0.0")
                    .abi_version("m20-sdk")
                    .payload(toolchain_payload())
                    .node(toolchain_node())
                    .exec_outcome("Example.Sdk.Sum", "failed", "Succeeded",
                                  blueprint::ExecOutcomeClass::kSuccess, false)
                    .exec_outcome("Example.Sdk.Sum", "problem", "Failed",
                                  blueprint::ExecOutcomeClass::kFailure, false)
                    .native_worker("typed_worker", "runtime/typed_worker.exe")
                    .build_package_spec();
    const auto validation = validate_plugin_package_spec(spec);
    for (const auto& diagnostic : validation.diagnostics) {
        INFO(diagnostic.code << ": " << diagnostic.message);
        CHECK(validation.ok());
    }
    REQUIRE(validation.ok());
    REQUIRE(spec.nodes.front().exec_outcomes.size() == 2);
    const auto parsed = plugin_package_spec_from_json(plugin_package_spec_to_json(spec).dump());
    REQUIRE(parsed.ok());
    const auto& outcomes = parsed.value().nodes.front().exec_outcomes;
    CHECK(outcomes[0].outcome_id == "failed");
    CHECK(outcomes[0].outcome_class == blueprint::ExecOutcomeClass::kSuccess);
    CHECK_FALSE(outcomes[0].terminal_allowed);
    CHECK(outcomes[1].outcome_id == "problem");
    CHECK(outcomes[1].outcome_class == blueprint::ExecOutcomeClass::kFailure);

    auto package = spec.plugin;
    REQUIRE(package.ok());
    package.package_spec_json = plugin_package_spec_to_json(spec).dump();
    const auto files = generate_sdk_files(package);
    const auto* package_file = find_file(files, "package-spec.json");
    REQUIRE(package_file != nullptr);
    const auto exported = plugin_package_spec_from_json(package_file->content);
    REQUIRE(exported.ok());
    CHECK(plugin_package_spec_to_json(exported.value()) == plugin_package_spec_to_json(spec));

    spec.nodes.front().exec_outcomes[1].terminal_allowed = true;
    CHECK(has_code(validate_plugin_package_spec(spec), "package_spec.failure_outcome_terminal"));
    spec.nodes.front().exec_outcomes.pop_back();
    CHECK(has_code(validate_plugin_package_spec(spec), "package_spec.base_exec_outcomes"));
}

TEST_CASE("composite packaging validates public bindings before writing archives",
          "[unit][plugin][sdk][composite][defensive]") {
    TempRoot temp;
    const std::string asset_id = "11111111-1111-4111-8111-111111111111";
    auto asset = composite_asset(asset_id);
    blueprint::Node node;
    node.id = "return";
    node.manifest_node_id = "Function.Return";
    node.inputs.push_back(blueprint::Pin{.id = "value",
                                         .display_name = "Value",
                                         .direction = blueprint::PinDirection::kInput,
                                         .kind = blueprint::PinKind::kData,
                                         .schema_id = "demo.value",
                                         .contract_version = 1,
                                         .type_id = "json",
                                         .adapter_id = {},
                                         .dataset_mapping_id = {},
                                         .exec = {}});
    auto output = node.inputs.front();
    output.id = "ordinary_output";
    output.direction = blueprint::PinDirection::kOutput;
    node.outputs.push_back(std::move(output));
    auto graph = asset.document.graph;
    graph.nodes.push_back(std::move(node));
    auto document = blueprint::BlueprintDocument::from_graph(std::move(graph));
    REQUIRE(document.ok());
    asset.document = std::move(document).value();
    write_text(temp.path / "root.oobp.json", asset.to_json());
    auto execution_digest = asset.document.compute_execution_digest();
    REQUIRE(execution_digest.ok());
    PluginPackageSpec spec;
    spec.format = std::string(kPluginPackageSpecV2Format);
    spec.plugin = build_arithmetic_example_plugin_package();
    spec.nodes.push_back(PackageNodeContract{std::string(kArithmeticExampleNodeId),
                                             PluginNodeRole::kAlgorithm, std::nullopt});
    spec.execution.kind = PackageExecutionKind::kBlueprintProgram;
    spec.execution.composite = CompositeProgramSpec{
        .root_asset_path = "root.oobp.json",
        .root_asset_id = asset_id,
        .content_digest = asset.document.content_digest,
        .execution_digest = execution_digest.value(),
        .max_call_depth = 64,
        .assets = {},
        .public_bindings = {CompositePublicPortBinding{.public_pin_id = "result",
                                                       .direction = CompositePortDirection::kOutput,
                                                       .kind = CompositePortKind::kData,
                                                       .schema_id = "demo.value",
                                                       .type_id = "json",
                                                       .internal_asset_id = asset_id,
                                                       .internal_node_id = "return",
                                                       .internal_pin_id = "value",
                                                       .field_path = {}}},
        .dependencies = {}};
    CompositeApkgBuildOptions options;
    options.authoring_root = temp.path;
    auto& binding = spec.execution.composite->public_bindings.front();
    bool valid = false;
    SECTION("valid public output maps to internal input") { valid = true; }
    SECTION("valid public input maps to internal output") {
        binding.direction = CompositePortDirection::kInput;
        binding.internal_pin_id = "ordinary_output";
        valid = true;
    }
    SECTION("ordinary output cannot expose a public output") {
        binding.internal_pin_id = "ordinary_output";
    }
    SECTION("input cannot target another internal input") {
        binding.direction = CompositePortDirection::kInput;
    }
    SECTION("missing node") { binding.internal_node_id = "missing"; }
    SECTION("missing pin") { binding.internal_pin_id = "missing"; }
    SECTION("nested asset cannot bypass the public root") { binding.internal_asset_id = "other"; }
    SECTION("kind mismatch") { binding.kind = CompositePortKind::kEvent; }
    SECTION("schema mismatch") { binding.schema_id = "other.schema"; }
    SECTION("type mismatch") { binding.type_id = "float64"; }
    const auto archive = temp.path / "result.apkg";
    const auto built = build_composite_apkg_archive(spec, archive, options);
    INFO((built.is_error() ? built.status().message() : "package built"));
    if (valid) {
        REQUIRE(built.ok());
        REQUIRE(std::filesystem::exists(archive));
    } else {
        REQUIRE(built.is_error());
        REQUIRE_FALSE(std::filesystem::exists(archive));
        REQUIRE(built.status().field_path().find("public_bindings[0]") != std::string::npos);
    }
}

TEST_CASE("package spec v2 preserves composite blueprint contracts",
          "[unit][plugin][sdk][package-spec][composite]") {
    PluginPackageSpec spec;
    spec.format = std::string(kPluginPackageSpecV2Format);
    spec.plugin = build_arithmetic_example_plugin_package();
    spec.nodes.push_back(PackageNodeContract{std::string(kArithmeticExampleNodeId),
                                             PluginNodeRole::kAlgorithm, std::nullopt,
                                             PluginNodeActivationMode::kExecAction});
    spec.execution.kind = PackageExecutionKind::kBlueprintProgram;
    spec.execution.composite = CompositeProgramSpec{
        .root_asset_path = "assets/pipeline.oobp.json",
        .root_asset_id = "11111111-1111-4111-8111-111111111111",
        .content_digest = std::string(64, 'a'),
        .execution_digest = std::string(64, 'b'),
        .max_call_depth = 64,
        .assets =
            {
                CompositeAssetSpec{
                    .asset_path = "assets/pipeline.oobp.json",
                    .asset_id = "11111111-1111-4111-8111-111111111111",
                    .asset_type = "workflow_blueprint",
                    .content_digest = std::string(64, 'a'),
                    .execution_digest = std::string(64, 'b'),
                },
                CompositeAssetSpec{
                    .asset_path = "assets/helper.oobp.json",
                    .asset_id = "22222222-2222-4222-8222-222222222222",
                    .asset_type = "function_blueprint",
                    .content_digest = std::string(64, 'e'),
                    .execution_digest = std::string(64, 'f'),
                },
            },
        .public_bindings =
            {
                CompositePublicPortBinding{
                    .public_pin_id = "input",
                    .direction = CompositePortDirection::kInput,
                    .kind = CompositePortKind::kData,
                    .schema_id = "openocean.arithmetic.request.v1",
                    .type_id = "json",
                    .internal_asset_id = "11111111-1111-4111-8111-111111111111",
                    .internal_node_id = "entry",
                    .internal_pin_id = "input",
                    .field_path = "",
                },
                CompositePublicPortBinding{
                    .public_pin_id = "completed",
                    .direction = CompositePortDirection::kOutput,
                    .kind = CompositePortKind::kExec,
                    .schema_id = "",
                    .type_id = "",
                    .internal_asset_id = "11111111-1111-4111-8111-111111111111",
                    .internal_node_id = "return",
                    .internal_pin_id = "completed",
                    .field_path = "",
                },
            },
        .dependencies =
            {
                PluginDependencySpec{
                    .plugin_id = "openocean.demo.dependency",
                    .version = "2.1.0",
                    .package_digest = std::string(64, 'c'),
                    .interface_hash = std::string(64, 'd'),
                },
            },
    };

    const auto validation = validate_plugin_package_spec(spec);
    REQUIRE(validation.ok());
    const auto json = plugin_package_spec_to_json(spec);
    REQUIRE(json.at("format") == kPluginPackageSpecV2Format);
    REQUIRE(json.at("execution").at("kind") == "blueprint_program");
    REQUIRE(json.at("execution").at("composite").at("assets").size() == 2);
    REQUIRE(json.at("execution").at("composite").at("dependencies").size() == 1);

    auto parsed = plugin_package_spec_from_json(json.dump());
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value().execution.kind == PackageExecutionKind::kBlueprintProgram);
    REQUIRE(parsed.value().execution.composite.has_value());
    REQUIRE(parsed.value().execution.composite->assets.size() == 2);
    REQUIRE(parsed.value().execution.composite->assets.at(1).asset_type == "function_blueprint");
    REQUIRE(parsed.value().execution.composite->public_bindings.size() == 2);
    REQUIRE(parsed.value().execution.composite->dependencies.front().version == "2.1.0");
    REQUIRE(plugin_package_spec_to_json(parsed.value()).dump() == json.dump());
}

TEST_CASE("package spec v2 rejects unsafe or ambiguous composite contracts",
          "[unit][plugin][sdk][package-spec][composite][defensive]") {
    PluginPackageSpec spec;
    spec.format = std::string(kPluginPackageSpecV2Format);
    spec.plugin = build_arithmetic_example_plugin_package();
    spec.nodes.push_back(PackageNodeContract{std::string(kArithmeticExampleNodeId),
                                             PluginNodeRole::kAlgorithm, std::nullopt,
                                             PluginNodeActivationMode::kExecAction});
    spec.execution.kind = PackageExecutionKind::kBlueprintProgram;
    spec.execution.composite = CompositeProgramSpec{
        .root_asset_path = "../escape.oobp.json",
        .root_asset_id = "root",
        .content_digest = "bad",
        .execution_digest = "bad",
        .max_call_depth = 0,
        .assets = {},
        .public_bindings = {},
        .dependencies = {},
    };
    CompositePublicPortBinding duplicate_binding;
    duplicate_binding.public_pin_id = "value";
    spec.execution.composite->public_bindings = {duplicate_binding, duplicate_binding};
    PluginDependencySpec duplicate_dependency;
    duplicate_dependency.plugin_id = "dep";
    duplicate_dependency.version = "1.0.0";
    spec.execution.composite->dependencies = {duplicate_dependency, duplicate_dependency};

    const auto validation = validate_plugin_package_spec(spec);
    REQUIRE_FALSE(validation.ok());
    REQUIRE(has_code(validation, "package_spec.composite_asset_path"));
    REQUIRE(has_code(validation, "package_spec.composite_call_depth"));
    REQUIRE(has_code(validation, "package_spec.composite_binding_duplicate"));
    REQUIRE(has_code(validation, "package_spec.dependency_duplicate"));
    REQUIRE(has_code(validation, "package_spec.dependency_digest"));
}

TEST_CASE("composite APKG bundles exact dependencies and installs into an empty store",
          "[unit][plugin][sdk][composite][bundle]") {
    TempRoot temp;
    const auto dependency_directory = temp.path / "dependency.apkg";
    auto dependency =
        build_apkg_package(build_arithmetic_example_plugin_package(), dependency_directory);
    REQUIRE(dependency.ok());
    const auto dependency_archive = temp.path / "dependency-archive.apkg";
    auto packed_dependency = pack_apkg_archive(dependency_directory, dependency_archive);
    REQUIRE(packed_dependency.ok());

    PluginInstallOptions dependency_install;
    dependency_install.plugin_store_root = temp.path / "build-store";
    auto installed_dependency = install_apkg_package(dependency_archive, dependency_install);
    REQUIRE(installed_dependency.ok());

    const auto asset_id = "11111111-1111-4111-8111-111111111111";
    auto asset = composite_asset(asset_id);
    const auto asset_path = temp.path / "assets" / "pipeline.oobp.json";
    write_text(asset_path, asset.to_json());
    auto execution_digest = asset.document.compute_execution_digest();
    REQUIRE(execution_digest.ok());

    PluginPackageSpec spec;
    spec.format = std::string(kPluginPackageSpecV2Format);
    spec.plugin = build_arithmetic_example_plugin_package();
    spec.plugin.spec.plugin_id = "openocean.composite.pipeline";
    spec.plugin.spec.name = "Composite Pipeline";
    spec.nodes.push_back(PackageNodeContract{std::string(kArithmeticExampleNodeId),
                                             PluginNodeRole::kAlgorithm, std::nullopt,
                                             PluginNodeActivationMode::kExecAction});
    spec.execution.kind = PackageExecutionKind::kBlueprintProgram;
    spec.execution.composite = CompositeProgramSpec{
        .root_asset_path = "assets/pipeline.oobp.json",
        .root_asset_id = asset_id,
        .content_digest = asset.document.content_digest,
        .execution_digest = execution_digest.value(),
        .max_call_depth = 64,
        .assets = {},
        .public_bindings = {},
        .dependencies =
            {
                PluginDependencySpec{
                    .plugin_id = packed_dependency.value().manifest.plugin_id,
                    .version = packed_dependency.value().manifest.version,
                    .package_digest = packed_dependency.value().package_digest,
                    .interface_hash = first_interface_hash(packed_dependency.value()),
                },
            },
    };

    CompositeApkgBuildOptions build_options;
    build_options.authoring_root = temp.path;
    build_options.dependency_store_root = dependency_install.plugin_store_root;
    build_options.bundle_dependencies = true;
    const auto composite_archive = temp.path / "composite.apkg";
    auto built = build_composite_apkg_archive(spec, composite_archive, build_options);
    INFO((built.is_error() ? built.status().message() : std::string{}));
    REQUIRE(built.ok());
    REQUIRE(find_file(built.value().files, "dependencies.lock.json") != nullptr);
    REQUIRE(std::count_if(built.value().files.begin(), built.value().files.end(),
                          [](const GeneratedFile& file) {
                              return file.kind == GeneratedFileKind::kBundledPackage;
                          }) == 1);

    PluginInstallOptions empty_store;
    empty_store.plugin_store_root = temp.path / "empty-store";
    auto installed = install_apkg_package(composite_archive, empty_store);
    INFO((installed.is_error() ? installed.status().message() : std::string{}));
    REQUIRE(installed.ok());

    std::ifstream registry_file(empty_store.plugin_store_root / "registry.json");
    REQUIRE(registry_file.is_open());
    const auto registry = nlohmann::json::parse(registry_file);
    REQUIRE(registry.at("packages").size() == 2);
    const auto contains_plugin = [&](std::string_view plugin_id) {
        return std::any_of(registry.at("packages").begin(), registry.at("packages").end(),
                           [&](const auto& entry) { return entry.at("plugin_id") == plugin_id; });
    };
    REQUIRE(contains_plugin("openocean.example.arithmetic"));
    REQUIRE(contains_plugin("openocean.composite.pipeline"));

    CompositeApkgBuildOptions reference_options = build_options;
    reference_options.bundle_dependencies = false;
    reference_options.dependency_store_root.clear();
    const auto reference_archive = temp.path / "composite-reference.apkg";
    auto referenced = build_composite_apkg_archive(spec, reference_archive, reference_options);
    REQUIRE(referenced.ok());
    PluginInstallOptions missing_dependency_store;
    missing_dependency_store.plugin_store_root = temp.path / "missing-dependency-store";
    auto missing_dependency = install_apkg_package(reference_archive, missing_dependency_store);
    REQUIRE(missing_dependency.is_error());
    REQUIRE_FALSE(
        std::filesystem::exists(missing_dependency_store.plugin_store_root / "registry.json"));

    auto drifted = spec;
    drifted.execution.composite->dependencies.front().package_digest =
        "xxh256:" + std::string(64, 'f');
    auto drifted_build =
        build_composite_apkg_archive(drifted, temp.path / "composite-drifted.apkg", build_options);
    REQUIRE(drifted_build.is_error());
}

TEST_CASE("composite APKG recursively bundles A to B to C into an empty store",
          "[unit][plugin][sdk][composite][bundle][recursive]") {
    TempRoot temp;
    PluginInstallOptions build_store;
    build_store.plugin_store_root = temp.path / "build-store";

    const auto c_directory = temp.path / "c.apkg";
    auto c_package = build_apkg_package(build_arithmetic_example_plugin_package(), c_directory);
    REQUIRE(c_package.ok());
    const auto c_archive = temp.path / "c-archive.apkg";
    auto c_packed = pack_apkg_archive(c_directory, c_archive);
    REQUIRE(c_packed.ok());
    REQUIRE(install_apkg_package(c_archive, build_store).ok());

    const auto make_composite = [&](std::string plugin_id, std::string asset_id,
                                    std::string asset_path,
                                    std::vector<PluginDependencySpec> dependencies,
                                    const std::filesystem::path& output, bool bundle_dependencies) {
        auto asset = composite_asset(asset_id);
        write_text(temp.path / asset_path, asset.to_json());
        auto execution_digest = asset.document.compute_execution_digest();
        REQUIRE(execution_digest.ok());

        PluginPackageSpec spec;
        spec.format = std::string(kPluginPackageSpecV2Format);
        spec.plugin = build_arithmetic_example_plugin_package();
        spec.plugin.spec.plugin_id = std::move(plugin_id);
        spec.plugin.spec.name = spec.plugin.spec.plugin_id;
        spec.nodes.push_back(PackageNodeContract{std::string(kArithmeticExampleNodeId),
                                                 PluginNodeRole::kAlgorithm, std::nullopt,
                                                 PluginNodeActivationMode::kExecAction});
        spec.execution.kind = PackageExecutionKind::kBlueprintProgram;
        spec.execution.composite = CompositeProgramSpec{
            .root_asset_path = std::move(asset_path),
            .root_asset_id = asset_id,
            .content_digest = asset.document.content_digest,
            .execution_digest = execution_digest.value(),
            .max_call_depth = 64,
            .assets = {},
            .public_bindings = {},
            .dependencies = std::move(dependencies),
        };
        CompositeApkgBuildOptions options;
        options.authoring_root = temp.path;
        options.dependency_store_root = build_store.plugin_store_root;
        options.bundle_dependencies = bundle_dependencies;
        return build_composite_apkg_archive(spec, output, options);
    };

    PluginDependencySpec c_lock{
        .plugin_id = c_packed.value().manifest.plugin_id,
        .version = c_packed.value().manifest.version,
        .package_digest = c_packed.value().package_digest,
        .interface_hash = first_interface_hash(c_packed.value()),
    };
    auto b = make_composite("openocean.composite.b", "22222222-2222-4222-8222-222222222222",
                            "assets/b.oobp.json", {c_lock}, temp.path / "b.apkg", false);
    REQUIRE(b.ok());
    auto b_installed = install_apkg_package(b.value().package_root, build_store);
    REQUIRE(b_installed.ok());

    PluginDependencySpec b_lock{
        .plugin_id = b.value().manifest.plugin_id,
        .version = b.value().manifest.version,
        .package_digest = b.value().package_digest,
        .interface_hash = first_interface_hash(b.value()),
    };
    auto a = make_composite("openocean.composite.a", "33333333-3333-4333-8333-333333333333",
                            "assets/a.oobp.json", {b_lock}, temp.path / "a.apkg", true);
    INFO((a.is_error() ? a.status().message() : std::string{}));
    REQUIRE(a.ok());
    REQUIRE(std::count_if(a.value().files.begin(), a.value().files.end(),
                          [](const GeneratedFile& file) {
                              return file.kind == GeneratedFileKind::kBundledPackage;
                          }) == 2);

    PluginInstallOptions empty_store;
    empty_store.plugin_store_root = temp.path / "empty-store";
    auto installed = install_apkg_package(a.value().package_root, empty_store);
    INFO((installed.is_error() ? installed.status().message() : std::string{}));
    REQUIRE(installed.ok());

    std::ifstream registry_file(empty_store.plugin_store_root / "registry.json");
    REQUIRE(registry_file.is_open());
    const auto registry = nlohmann::json::parse(registry_file);
    REQUIRE(registry.at("packages").size() == 3);
    const auto contains = [&](std::string_view plugin_id) {
        return std::any_of(registry.at("packages").begin(), registry.at("packages").end(),
                           [&](const auto& entry) { return entry.at("plugin_id") == plugin_id; });
    };
    CHECK(contains("openocean.composite.a"));
    CHECK(contains("openocean.composite.b"));
    CHECK(contains("openocean.example.arithmetic"));

    // Fail only after bundled dependencies have been published. Rollback must
    // reuse the outer writer guard rather than reacquiring and refusing itself.
    PluginInstallOptions rollback_store;
    rollback_store.plugin_store_root = temp.path / "rollback-store";
    const auto directory_token = [](std::string value) {
        for (auto& ch : value) {
            if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')))
                ch = '_';
        }
        return value;
    };
    const auto conflicting_root = rollback_store.plugin_store_root /
                                  directory_token(a.value().manifest.plugin_id) /
                                  directory_token(a.value().manifest.version);
    std::filesystem::create_directories(conflicting_root);
    auto rejected = install_apkg_package(a.value().package_root, rollback_store);
    REQUIRE_FALSE(rejected.ok());
    REQUIRE(rejected.status().code() == ErrorCode::kPluginVersionMismatch);
    REQUIRE(rejected.status().message().find("rollback failed") == std::string::npos);
    std::ifstream rolled_back_file(rollback_store.plugin_store_root / "registry.json");
    REQUIRE(rolled_back_file.is_open());
    REQUIRE(nlohmann::json::parse(rolled_back_file).at("packages").empty());
    REQUIRE(std::filesystem::is_directory(conflicting_root));
}
