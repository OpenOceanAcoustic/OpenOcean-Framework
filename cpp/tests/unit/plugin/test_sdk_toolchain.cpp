#include "openocean/plugin/sdk.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

using namespace openocean;
using namespace openocean::plugin;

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

bool has_code(const contracts::ContractValidationResult& result,
              const std::string& code) {
    return std::any_of(result.diagnostics.begin(),
                       result.diagnostics.end(),
                       [&](const auto& diagnostic) {
                           return diagnostic.code == code;
                       });
}

const GeneratedFile* find_file(const std::vector<GeneratedFile>& files,
                               const std::string& path) {
    const auto it = std::find_if(files.begin(), files.end(), [&](const auto& file) {
        return file.relative_path.generic_string() == path;
    });
    return it == files.end() ? nullptr : &(*it);
}

void write_text(const std::filesystem::path& path, std::string_view content) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    REQUIRE(file.is_open());
    file << content;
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
        .domain_role(core::DomainRole::kControl)
        .input_schema("example.sdk.sum_request.v1")
        .output_schema("example.sdk.sum_request.v1")
        .input_mode(InputMode::kMemory)
        .streaming_mode(StreamingMode::kNone)
        .build();
}

}  // namespace

TEST_CASE("SDK Toolchain: interface_bind emits stable package and generated files",
          "[unit][plugin][sdk][toolchain]") {
    auto package = interface_bind("openocean.example.sdk_toolchain",
                                  "SDK Toolchain Example",
                                  "1.0.0")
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

TEST_CASE("SDK Toolchain: validation rejects unsafe declarations and files",
          "[unit][plugin][sdk][toolchain][defensive]") {
    auto invalid_package = interface_bind("openocean.invalid.sdk",
                                          "Invalid SDK",
                                          "1.0.0")
        .payload(toolchain_payload())
        .node(toolchain_node())
        .executor_kind(SdkExecutorKind::kUnknown)
        .build_package();
    REQUIRE_FALSE(invalid_package.ok());
    REQUIRE(has_code(invalid_package.stubs.validation, "OO-SDK-BIND-001"));

    std::vector<GeneratedFile> files{
        GeneratedFile{GeneratedFileKind::kManifestJson, "../manifest.json", "{}"},
        GeneratedFile{GeneratedFileKind::kManifestJson, "safe.json", "{}"},
        GeneratedFile{GeneratedFileKind::kSchemaJson, "safe.json", "{}"},
        GeneratedFile{GeneratedFileKind::kCppStub,
                      "nul.hpp",
                      std::string("abc\0def", 7)},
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
    REQUIRE(std::filesystem::is_regular_file(install_options.plugin_store_root / "registry.json"));
    REQUIRE(reloads.acquire_generation()->find_manifest(kArithmeticExamplePluginId,
                                                        kArithmeticExamplePluginVersion) != nullptr);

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
    REQUIRE(reloads.acquire_generation()->find_manifest(kArithmeticExamplePluginId,
                                                        "0.14.5") != nullptr);
    REQUIRE(reloads.acquire_generation()->find_manifest(kArithmeticExamplePluginId,
                                                        "0.14.6") != nullptr);

    runtime::NodeExecutorRegistry registry;
    REQUIRE(install_arithmetic_example_executor(registry).ok());
    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    auto plan = arithmetic_example_execution_plan("sdk_sum");
    runtime::RunContext ctx("sdk-toolchain-smoke", "SDK toolchain smoke");
    ctx.put_data("sdk_sum",
                 std::string(kArithmeticInputPinId),
                 std::string(kArithmeticRequestSchemaId),
                 std::string(kArithmeticRequestTypeId),
                 arithmetic_example_input_payload(1.0, 1.0));
    const auto run = executor.execute(plan, ctx);
    REQUIRE(run.all_succeeded);
}

TEST_CASE("SDK Toolchain: inspector rejects corrupted or malicious packages",
          "[unit][plugin][sdk][toolchain][defensive]") {
    TempRoot temp;
    auto built = build_apkg_package(build_arithmetic_example_plugin_package(),
                                    temp.path / "corrupt.apkg");
    REQUIRE(built.ok());

    write_text(temp.path / "corrupt.apkg" / "manifest.json", R"({"plugin_id":"tampered"})");
    auto corrupt = inspect_apkg_package(temp.path / "corrupt.apkg");
    REQUIRE(corrupt.is_error());
    REQUIRE(corrupt.status().code() == ErrorCode::kCacheCorrupt);

    const auto malicious_root = temp.path / "malicious.apkg";
    write_text(malicious_root / "package.json",
               R"({"format":"openocean.apkg.directory.v1"})");
    write_text(malicious_root / "manifest.json",
               build_arithmetic_example_plugin_package().manifest().to_json());
    write_text(malicious_root / "digests.json",
               R"({"format":"openocean.apkg.digests.v1","package_digest":"x","files":{"../evil":"x"}})");
    auto malicious = inspect_apkg_package(malicious_root);
    REQUIRE(malicious.is_error());
    REQUIRE(malicious.status().code() == ErrorCode::kInvalidArgument);
}
