#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/plugin/package_catalog.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/resource/scoped_temp_dir.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"

using namespace openocean;
using namespace openocean::plugin;

namespace {

bool has_code(const contracts::ContractValidationResult& result, std::string_view code) {
    return std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                       [&](const auto& diagnostic) { return diagnostic.code == code; });
}

bool has_target(const PluginStubPackage& package, PluginStubTarget target) {
    return std::any_of(package.descriptors.begin(), package.descriptors.end(),
                       [&](const auto& descriptor) { return descriptor.target == target; });
}

const PluginStubDescriptor* find_target(const PluginStubPackage& package, PluginStubTarget target) {
    const auto it =
        std::find_if(package.descriptors.begin(), package.descriptors.end(),
                     [&](const auto& descriptor) { return descriptor.target == target; });
    return it == package.descriptors.end() ? nullptr : &(*it);
}

std::string text(const runtime::RunContext::DataPayload& payload) {
    return std::string(payload.begin(), payload.end());
}

contracts::PayloadValueType all_value_types(std::size_t index) {
    static constexpr contracts::PayloadValueType kTypes[] = {
        contracts::PayloadValueType::kString,        contracts::PayloadValueType::kFloat64,
        contracts::PayloadValueType::kInt64,         contracts::PayloadValueType::kBool,
        contracts::PayloadValueType::kJson,          contracts::PayloadValueType::kArrayFloat64,
        contracts::PayloadValueType::kTensorFloat64, contracts::PayloadValueType::kArtifactRef,
        contracts::PayloadValueType::kUnknown,       static_cast<contracts::PayloadValueType>(999),
    };
    return kTypes[index];
}

}  // namespace

TEST_CASE("PluginSdk: builds auditable arithmetic package", "[unit][plugin][sdk][m14]") {
    const auto package = build_arithmetic_example_plugin_package();

    REQUIRE(package.ok());
    REQUIRE(package.spec.plugin_id == std::string(kArithmeticExamplePluginId));
    REQUIRE(package.manifest().plugin_id == std::string(kArithmeticExamplePluginId));
    REQUIRE(package.export_result.payloads.size() == 2);
    REQUIRE(package.stubs.descriptors.size() == 4);
    REQUIRE(has_target(package.stubs, PluginStubTarget::kCppSdk));
    REQUIRE(has_target(package.stubs, PluginStubTarget::kPythonPydantic));
    REQUIRE(has_target(package.stubs, PluginStubTarget::kCommandExecutable));

    PluginManifestValidator manifest_validator;
    REQUIRE(manifest_validator.validate(package.manifest()).ok());
    for (const auto& payload : package.export_result.payloads) {
        REQUIRE(payload.schema.validate().ok());
        const auto parsed = contracts::PayloadSchema::from_json(payload.schema.to_json());
        REQUIRE(parsed.ok());
        REQUIRE(parsed.value() == payload.schema);
    }

    const auto manifest_roundtrip = PluginManifest::from_json(package.manifest().to_json());
    REQUIRE(manifest_roundtrip == package.manifest());
}

TEST_CASE("PluginSdk: generated stubs keep ordered payload metadata", "[unit][plugin][sdk][m14]") {
    const auto package = build_arithmetic_example_plugin_package();
    REQUIRE(package.ok());

    const auto* python_stub = find_target(package.stubs, PluginStubTarget::kPythonPydantic);
    REQUIRE(python_stub != nullptr);
    REQUIRE(python_stub->schema_id == std::string(kArithmeticRequestSchemaId));
    REQUIRE(python_stub->field_order == std::vector<std::string>{"lhs", "rhs"});

    const auto body = plugin_stub_body(*python_stub).value();
    REQUIRE(body.at("target") == "python_pydantic");
    REQUIRE(body.at("class_name") == "SumRequestPayload");
    REQUIRE(body.at("fields").at(0).at("id") == "lhs");
    REQUIRE(body.at("fields").at(1).at("id") == "rhs");
    REQUIRE(body.at("class_source").get<std::string>().find("class SumRequestPayload") !=
            std::string::npos);

    const auto* command_stub = find_target(package.stubs, PluginStubTarget::kCommandExecutable);
    REQUIRE(command_stub != nullptr);
    const auto command_body = plugin_stub_body(*command_stub).value();
    REQUIRE(command_stub->transport == "process");
    REQUIRE(command_body.at("arguments").at(0) == "--input");
    REQUIRE(command_body.at("staging").at("require_json_output") == true);
}

TEST_CASE("PluginSdk: builders support explicit SDK declarations", "[unit][plugin][sdk][m14]") {
    EditorFieldSpec threshold;
    threshold.id = "threshold";
    threshold.type = contracts::PayloadValueType::kFloat64;
    threshold.required = false;
    threshold.default_value = "0.5";
    threshold.display_order = 2;

    auto payload = SdkPayloadBuilder("example.builder.payload.v1", "1")
                       .description("Builder payload")
                       .field("name", contracts::PayloadValueType::kString, true, 1)
                       .field(std::move(threshold))
                       .build();

    auto node = SdkNodeBuilder("Example.Builder.Node", "Builder Node")
                    .parameter_schema("example.builder.payload.v1")
                    .input_schema("example.builder.payload.v1")
                    .output_schema("example.builder.payload.v1")
                    .input_mode(InputMode::kOfflineFile)
                    .streaming_mode(StreamingMode::kOutput)
                    .build();

    auto spec = PluginSdkBuilder("openocean.example.builder", "Builder Example", "1.0.0")
                    .abi_version("m14")
                    .runtime_requirement(RuntimeRequirement{"openocean.runtime", ">=0.14"})
                    .payload(std::move(payload))
                    .node(std::move(node))
                    .build();

    auto export_result = export_editor_plugin(spec);
    REQUIRE(export_result.ok());
    REQUIRE(export_result.payloads.front().schema.fields.front().id == "name");
    REQUIRE(export_result.manifest.nodes.front().parameter_schemas.size() == 1);
    REQUIRE(export_result.manifest.nodes.front().input_modes.front() == InputMode::kOfflineFile);
    REQUIRE(export_result.manifest.nodes.front().streaming_modes.front() == StreamingMode::kOutput);
}

TEST_CASE("PluginSdk: validates malformed stub packages defensively", "[unit][plugin][sdk][m14]") {
    PluginStubPackage empty;
    auto empty_result = validate_stub_package(empty);
    REQUIRE_FALSE(empty_result.ok());
    REQUIRE(has_code(empty_result, "OO-SDK-STUB-001"));

    PluginStubDescriptor invalid;
    invalid.target = PluginStubTarget::kUnknown;
    invalid.name = "dup";
    invalid.body_json = "{";

    PluginStubDescriptor duplicate = invalid;
    duplicate.target = PluginStubTarget::kPythonPydantic;
    duplicate.plugin_id = "openocean.invalid";
    duplicate.plugin_version = "1";
    duplicate.entrypoint = "InvalidPayload";
    duplicate.body_json = R"({"ok":true})";

    PluginStubPackage package;
    package.descriptors = {invalid, duplicate};
    auto result = validate_stub_package(package);

    REQUIRE_FALSE(result.ok());
    REQUIRE(has_code(result, "OO-SDK-STUB-002"));
    REQUIRE(has_code(result, "OO-SDK-STUB-004"));
    REQUIRE(has_code(result, "OO-SDK-STUB-005"));
    REQUIRE(has_code(result, "OO-SDK-STUB-006"));
    REQUIRE(has_code(result, "OO-SDK-STUB-007"));
    REQUIRE(has_code(result, "OO-SDK-STUB-009"));
    REQUIRE(has_code(result, "OO-SDK-STUB-010"));
    REQUIRE(has_code(result, "OO-SDK-STUB-011"));

    PluginStubDescriptor missing_name_and_body;
    missing_name_and_body.target = PluginStubTarget::kCppSdk;
    missing_name_and_body.plugin_id = "openocean.invalid";
    missing_name_and_body.plugin_version = "1";
    missing_name_and_body.entrypoint = "factory";

    PluginStubDescriptor command_without_manifest;
    command_without_manifest.target = PluginStubTarget::kCommandExecutable;
    command_without_manifest.name = "command_without_manifest";
    command_without_manifest.plugin_id = "openocean.invalid";
    command_without_manifest.plugin_version = "1";
    command_without_manifest.entrypoint = "tool.exe";
    command_without_manifest.body_json = R"({"ok":true})";

    PluginStubPackage missing_fields;
    missing_fields.descriptors = {missing_name_and_body, command_without_manifest};
    auto missing_result = validate_stub_package(missing_fields);

    REQUIRE_FALSE(missing_result.ok());
    REQUIRE(has_code(missing_result, "OO-SDK-STUB-003"));
    REQUIRE(has_code(missing_result, "OO-SDK-STUB-008"));
    REQUIRE(has_code(missing_result, "OO-SDK-STUB-012"));
}

TEST_CASE("PluginSdk: target conversions are stable", "[unit][plugin][sdk][m14]") {
    REQUIRE(to_string(PluginStubTarget::kCppSdk) == "cpp_sdk");
    REQUIRE(to_string(PluginStubTarget::kPythonPydantic) == "python_pydantic");
    REQUIRE(to_string(PluginStubTarget::kCommandExecutable) == "command_executable");
    REQUIRE(to_string(PluginStubTarget::kUnknown) == "unknown");
    REQUIRE(to_string(static_cast<PluginStubTarget>(999)) == "unknown");
    REQUIRE(plugin_stub_target_from_string("cpp_sdk") == PluginStubTarget::kCppSdk);
    REQUIRE(plugin_stub_target_from_string("python_pydantic") == PluginStubTarget::kPythonPydantic);
    REQUIRE(plugin_stub_target_from_string("command_executable") ==
            PluginStubTarget::kCommandExecutable);
    REQUIRE(plugin_stub_target_from_string("missing") == PluginStubTarget::kUnknown);
}

TEST_CASE("PluginSdk: python descriptor maps supported payload field types",
          "[unit][plugin][sdk][m14]") {
    EditorPayloadSpec payload;
    payload.schema_id = "example.types.v1";
    payload.schema_version = "1";
    for (std::size_t i = 0; i < 10; ++i) {
        EditorFieldSpec field;
        field.id = "f" + std::to_string(i);
        field.display_name = field.id;
        field.type = all_value_types(i);
        field.required = (i % 2U) == 0U;
        if (i == 1U) field.default_value = "1.5";
        field.display_order = i + 1U;
        payload.fields.push_back(std::move(field));
    }
    EditorPluginSpec spec;
    spec.plugin_id = "openocean.example.types";
    spec.name = "Types";
    spec.version = "1";
    spec.payloads = {payload};
    spec.nodes.push_back(SdkNodeBuilder("Example.Types", "Types")
                             .input_schema(payload.schema_id)
                             .output_schema(payload.schema_id)
                             .build());

    const auto descriptor = build_python_pydantic_stub_descriptor(spec, payload, "TypesPayload");
    REQUIRE(descriptor.field_order.size() == payload.fields.size());
    const auto body = plugin_stub_body(descriptor).value();
    const auto source = body.at("class_source").get<std::string>();
    REQUIRE(source.find("f0: str") != std::string::npos);
    REQUIRE(source.find("f1: float | None") != std::string::npos);
    REQUIRE(source.find("default=1.5") != std::string::npos);
    REQUIRE(source.find("f2: int") != std::string::npos);
    REQUIRE(source.find("f3: bool | None") != std::string::npos);
    REQUIRE(source.find("f4: dict[str, object]") != std::string::npos);
    REQUIRE(source.find("f5: list[float] | None") != std::string::npos);
    REQUIRE(source.find("f7: str | None") != std::string::npos);
    REQUIRE(source.find("f8: object") != std::string::npos);
    REQUIRE(source.find("f9: object | None") != std::string::npos);

    EditorPayloadSpec empty_payload;
    empty_payload.schema_id = "example.empty.v1";
    empty_payload.schema_version = "1";
    const auto empty_descriptor =
        build_python_pydantic_stub_descriptor(spec, empty_payload, "EmptyPayload");
    const auto empty_body = plugin_stub_body(empty_descriptor).value();
    REQUIRE(empty_body.at("class_source").get<std::string>().find("pass") != std::string::npos);
}

TEST_CASE("PluginSdk: descriptor equality compares the full audit surface",
          "[unit][plugin][sdk][m14]") {
    const auto package = build_arithmetic_example_plugin_package();
    REQUIRE(package.ok());
    REQUIRE(package.stubs.descriptors.size() >= 2);

    auto lhs = package.stubs.descriptors.front();
    auto rhs = lhs;
    REQUIRE(lhs == rhs);
    rhs.protocol = "changed";
    REQUIRE(lhs != rhs);
}

TEST_CASE("PluginSdk: arithmetic runtime sample executes 1 plus 1",
          "[unit][plugin][sdk][runtime][m14]") {
    runtime::NodeExecutorRegistry registry;
    REQUIRE(install_arithmetic_example_executor(registry).ok());
    REQUIRE_FALSE(install_arithmetic_example_executor(registry).ok());

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);

    auto plan = arithmetic_example_execution_plan("sum_node");
    runtime::RunContext ctx("run-m14-sdk", "M14 SDK arithmetic sample");
    ctx.put_data("sum_node", std::string(kArithmeticInputPinId),
                 std::string(kArithmeticRequestSchemaId), std::string(kArithmeticRequestTypeId),
                 arithmetic_example_input_payload(1.0, 1.0));

    const auto result = executor.execute(plan, ctx);

    REQUIRE(result.all_succeeded);
    REQUIRE(result.succeeded == 1);
    REQUIRE(ctx.has_data("sum_node", std::string(kArithmeticOutputPinId),
                         std::string(kArithmeticResultSchemaId),
                         std::string(kArithmeticResultTypeId)));

    const auto output =
        ctx.get_data("sum_node", std::string(kArithmeticOutputPinId),
                     std::string(kArithmeticResultSchemaId), std::string(kArithmeticResultTypeId));
    const auto parsed = nlohmann::json::parse(text(output));
    REQUIRE(parsed.at("sum").get<double>() == 2.0);

    const auto attrs = ctx.node_provenance_attributes("sum_node");
    REQUIRE(attrs.at("plugin.id") == std::string(kArithmeticExamplePluginId));
    REQUIRE(attrs.at("input.schema_id") == std::string(kArithmeticRequestSchemaId));
    REQUIRE(attrs.at("output.schema_id") == std::string(kArithmeticResultSchemaId));
}

TEST_CASE("PluginSdk: arithmetic runtime sample rejects unsafe inputs",
          "[unit][plugin][sdk][runtime][m14]") {
    runtime::NodeExecutorRegistry registry;
    REQUIRE(install_arithmetic_example_executor(registry).ok());

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);

    SECTION("empty node id falls back to a stable sample id") {
        const auto plan = arithmetic_example_execution_plan("");
        REQUIRE(plan.nodes.front().node_id == "arithmetic_sum");
        REQUIRE(plan.topological_order.front() == "arithmetic_sum");
    }

    SECTION("missing input fails") {
        runtime::RunContext ctx("run-m14-missing-input", "missing input");
        const auto result = executor.execute(arithmetic_example_execution_plan("missing"), ctx);
        REQUIRE_FALSE(result.all_succeeded);
        REQUIRE(result.failed == 1);
        REQUIRE(ctx.diagnostic_sink().error_count() == 1);
    }

    SECTION("missing input pin fails") {
        auto plan = arithmetic_example_execution_plan("bad_input_pin");
        plan.nodes.front().inputs.clear();
        runtime::RunContext ctx("run-m14-bad-input-pin", "bad input pin");
        const auto result = executor.execute(plan, ctx);
        REQUIRE_FALSE(result.all_succeeded);
        REQUIRE(result.failed == 1);
        REQUIRE(ctx.diagnostic_sink().error_count() == 1);
    }

    SECTION("malformed JSON fails") {
        runtime::RunContext ctx("run-m14-bad-json", "bad json");
        ctx.put_data("bad", std::string(kArithmeticInputPinId),
                     std::string(kArithmeticRequestSchemaId), std::string(kArithmeticRequestTypeId),
                     runtime::RunContext::DataPayload{'{'});
        const auto result = executor.execute(arithmetic_example_execution_plan("bad"), ctx);
        REQUIRE_FALSE(result.all_succeeded);
        REQUIRE(result.failed == 1);
        REQUIRE(ctx.diagnostic_sink().error_count() == 1);
    }

    SECTION("non numeric field fails") {
        runtime::RunContext ctx("run-m14-bad-field", "bad field");
        const std::string payload = R"({"lhs":"1","rhs":1})";
        ctx.put_data("bad_field", std::string(kArithmeticInputPinId),
                     std::string(kArithmeticRequestSchemaId), std::string(kArithmeticRequestTypeId),
                     runtime::RunContext::DataPayload(payload.begin(), payload.end()));
        const auto result = executor.execute(arithmetic_example_execution_plan("bad_field"), ctx);
        REQUIRE_FALSE(result.all_succeeded);
        REQUIRE(result.failed == 1);
        REQUIRE(ctx.diagnostic_sink().error_count() == 1);
    }

    SECTION("missing output pin fails before publishing data") {
        auto plan = arithmetic_example_execution_plan("bad_output");
        plan.nodes.front().outputs.clear();
        runtime::RunContext ctx("run-m14-bad-output", "bad output");
        ctx.put_data("bad_output", std::string(kArithmeticInputPinId),
                     std::string(kArithmeticRequestSchemaId), std::string(kArithmeticRequestTypeId),
                     arithmetic_example_input_payload(1.0, 1.0));
        const auto result = executor.execute(plan, ctx);
        REQUIRE_FALSE(result.all_succeeded);
        REQUIRE(result.failed == 1);
        REQUIRE_FALSE(ctx.has_data("bad_output", std::string(kArithmeticOutputPinId),
                                   std::string(kArithmeticResultSchemaId),
                                   std::string(kArithmeticResultTypeId)));
    }
}

TEST_CASE("SDK installation preserves another transaction's staging and temp files",
          "[unit][plugin][sdk][stability]") {
    resource::ScopedTempDir temporary("openocean-sdk-isolation-");
    const auto root = std::filesystem::path(temporary.path());
    const auto package_root = root / "package.apkg";
    const auto built = build_apkg_package(build_arithmetic_example_plugin_package(), package_root);
    INFO((built.ok() ? std::string{} : built.status().message()));
    REQUIRE(built.ok());
    const auto store = root / "store";
    const auto sibling = store / ".staging" / "another-transaction" / "retained";
    std::filesystem::create_directories(sibling.parent_path());
    {
        std::ofstream marker(sibling);
        marker << "owned by another transaction";
    }
    const auto fixed_temp = store / "registry.json.tmp";
    {
        std::ofstream marker(fixed_temp);
        marker << "must not be overwritten";
    }
    PluginInstallOptions options;
    options.plugin_store_root = store;
    const auto installed = install_apkg_package(package_root, options);
    REQUIRE(installed.ok());
    REQUIRE(std::filesystem::exists(sibling));
    REQUIRE(std::filesystem::exists(fixed_temp));
    std::ifstream retained(fixed_temp);
    std::string content;
    std::getline(retained, content);
    REQUIRE(content == "must not be overwritten");
    retained.close();
    REQUIRE(uninstall_apkg_package(installed.value().manifest.plugin_id,
                                   installed.value().manifest.version, options)
                .ok());
    REQUIRE(std::filesystem::exists(sibling));
    REQUIRE(std::filesystem::exists(fixed_temp));
}

TEST_CASE("SDK installation refuses a corrupt registry without replacing it",
          "[unit][plugin][sdk][stability]") {
    resource::ScopedTempDir temporary("openocean-sdk-corrupt-registry-");
    const auto root = std::filesystem::path(temporary.path());
    const auto package_root = root / "package.apkg";
    const auto built = build_apkg_package(build_arithmetic_example_plugin_package(), package_root);
    INFO((built.ok() ? std::string{} : built.status().message()));
    REQUIRE(built.ok());
    const auto store = root / "store";
    std::filesystem::create_directories(store);
    {
        std::ofstream registry(store / "registry.json");
        registry << "corrupt original registry";
    }
    PluginInstallOptions options;
    options.plugin_store_root = store;
    const auto installed = install_apkg_package(package_root, options);
    REQUIRE_FALSE(installed.ok());
    REQUIRE(installed.status().code() == ErrorCode::kCacheCorrupt);
    REQUIRE(installed.status().field_path() == "registry.json");
    std::ifstream registry(store / "registry.json");
    std::string content;
    std::getline(registry, content);
    REQUIRE(content == "corrupt original registry");
}

TEST_CASE("Preparation checks an exact package once and rechecks in the next run",
          "[unit][plugin][performance]") {
    resource::ScopedTempDir temporary("openocean-preparation-inspection-");
    const auto root = std::filesystem::path(temporary.path());
    const auto package_root = root / "package.apkg";
    const auto built = build_apkg_package(build_arithmetic_example_plugin_package(), package_root);
    INFO((built.ok() ? std::string{} : built.status().message()));
    REQUIRE(built.ok());
    PluginInstallOptions options;
    options.plugin_store_root = root / "store";
    auto installed = install_apkg_package(package_root, options);
    REQUIRE(installed.ok());
    auto entries = list_installed_plugins(options.plugin_store_root);
    REQUIRE(entries.ok());
    REQUIRE(entries.value().size() == 1);
    const auto& entry = entries.value().front();
    auto session = std::make_shared<PackageInspectionSession>(128U * 1024U * 1024U);
    REQUIRE(inspect_for_preparation(entry, session).ok());
    {
        std::ofstream damaged(entry.install_root / "manifest.json", std::ios::app);
        damaged << "broken";
    }
    // A preparation owns a fixed checked description under the store's read gate.
    REQUIRE(inspect_for_preparation(entry, session).ok());
    auto next = std::make_shared<PackageInspectionSession>(128U * 1024U * 1024U);
    REQUIRE_FALSE(inspect_for_preparation(entry, next).ok());
}
