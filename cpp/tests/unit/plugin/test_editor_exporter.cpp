#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <string>

#include "openocean/plugin/editor_exporter.hpp"

using namespace openocean;
using namespace openocean::plugin;

namespace {

EditorFieldSpec field(std::string id, contracts::PayloadValueType type, bool required,
                      std::size_t order) {
    EditorFieldSpec spec;
    spec.id = std::move(id);
    spec.display_name = spec.id;
    spec.type = type;
    spec.required = required;
    spec.display_order = order;
    return spec;
}

EditorPayloadSpec sum_request_payload() {
    EditorPayloadSpec payload;
    payload.schema_id = "example.arithmetic.sum_request.v1";
    payload.schema_version = "1";
    payload.description = "Editor generated request payload for arithmetic sum.";
    payload.fields = {
        field("rhs", contracts::PayloadValueType::kFloat64, true, 2),
        field("lhs", contracts::PayloadValueType::kFloat64, true, 1),
    };
    payload.fields[0].unit = "1";
    payload.fields[0].group = "Operands";
    payload.fields[0].visibility = "normal";
    payload.fields[0].widget = "number";
    payload.fields[0].connectable = true;
    payload.fields[1].unit = "1";
    payload.fields[1].group = "Operands";
    payload.fields[1].visibility = "primary";
    payload.fields[1].widget = "number";
    payload.fields[1].connectable = true;
    return payload;
}

EditorPayloadSpec sum_result_payload() {
    EditorPayloadSpec payload;
    payload.schema_id = "example.arithmetic.sum_result.v1";
    payload.schema_version = "1";
    payload.description = "Editor generated result payload for arithmetic sum.";
    payload.fields = {
        field("sum", contracts::PayloadValueType::kFloat64, true, 1),
    };
    payload.fields[0].unit = "1";
    return payload;
}

EditorPayloadSpec fixed_value_payload() {
    EditorPayloadSpec payload;
    payload.schema_id = "example.arithmetic.fixed_increment.v1";
    payload.schema_version = "1";
    payload.description = "Payload used by fixed-value and field-mapping examples.";
    payload.fields = {
        field("increment", contracts::PayloadValueType::kFloat64, false, 1),
    };
    payload.fields[0].default_value = "1.0";
    return payload;
}

EditorPluginSpec arithmetic_plugin_spec() {
    EditorPluginSpec spec;
    spec.plugin_id = "openocean.example.arithmetic";
    spec.name = "OpenOcean Arithmetic Example";
    spec.version = "0.14.4";
    spec.abi_version = "m14";
    spec.runtime_requirements = {RuntimeRequirement{"openocean.runtime", ">=0.14"}};
    spec.payloads = {sum_request_payload(), sum_result_payload(), fixed_value_payload()};

    EditorNodeSpec node;
    node.id = "Example.Arithmetic.Sum";
    node.display_name = "Sum";
    node.input_schema_ids = {"example.arithmetic.sum_request.v1",
                             "example.arithmetic.fixed_increment.v1"};
    node.output_schema_ids = {"example.arithmetic.sum_result.v1"};
    node.input_modes = {InputMode::kMemory};
    node.streaming_modes = {StreamingMode::kNone};
    spec.nodes.push_back(std::move(node));
    return spec;
}

bool has_diagnostic_code(const contracts::ContractValidationResult& result, std::string_view code) {
    return std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                       [&](const auto& diagnostic) { return diagnostic.code == code; });
}

std::string first_field_id_from_payload_json(const std::string& json_text) {
    auto parsed = nlohmann::json::parse(json_text);
    return parsed.at("fields").at(0).at("id").get<std::string>();
}

}  // namespace

TEST_CASE("EditorExporter: exports plugin manifest and payload schemas", "[unit][plugin][editor]") {
    auto result = export_editor_plugin(arithmetic_plugin_spec());

    REQUIRE(result.ok());
    REQUIRE(result.manifest.plugin_id == "openocean.example.arithmetic");
    REQUIRE(result.manifest.nodes.size() == 1);
    REQUIRE(result.payloads.size() == 3);

    const auto& request_schema = result.payloads[0].schema;
    REQUIRE(request_schema.schema_id == "example.arithmetic.sum_request.v1");
    REQUIRE(request_schema.fields.size() == 2);
    REQUIRE(request_schema.fields[0].id == "lhs");
    REQUIRE(request_schema.fields[1].id == "rhs");

    PluginManifestValidator manifest_validator;
    REQUIRE(manifest_validator.validate(result.manifest).ok());
    for (const auto& payload : result.payloads) {
        REQUIRE(payload.schema.validate().ok());
    }
}

TEST_CASE("EditorExporter: generated manifest and schema round-trip through JSON",
          "[unit][plugin][editor]") {
    auto result = export_editor_plugin(arithmetic_plugin_spec());
    REQUIRE(result.ok());

    auto manifest = PluginManifest::from_json(result.manifest.to_json());
    REQUIRE(manifest == result.manifest);

    for (const auto& payload : result.payloads) {
        auto parsed = contracts::PayloadSchema::from_json(payload.schema.to_json());
        REQUIRE(parsed.ok());
        REQUIRE(parsed.value() == payload.schema);
    }
}

TEST_CASE("EditorExporter: editor JSON preserves display order and metadata",
          "[unit][plugin][editor]") {
    auto result = export_editor_plugin(arithmetic_plugin_spec());
    REQUIRE(result.ok());

    const auto& payload_json = result.payloads[0].editor_json;
    REQUIRE(first_field_id_from_payload_json(payload_json) == "lhs");
    REQUIRE(payload_json.find("\"display_order\":1") < payload_json.find("\"display_order\":2"));
    REQUIRE(payload_json.find("\"editor\"") != std::string::npos);
    REQUIRE(payload_json.find("\"group\":\"Operands\"") != std::string::npos);
    REQUIRE(payload_json.find("\"visibility\":\"primary\"") != std::string::npos);
    REQUIRE(payload_json.find("\"widget\":\"number\"") != std::string::npos);
    REQUIRE(payload_json.find("\"connectable\":true") != std::string::npos);

    auto manifest_json = nlohmann::json::parse(result.manifest_json);
    REQUIRE(manifest_json.at("plugin_id") == "openocean.example.arithmetic");
    REQUIRE(manifest_json.at("nodes").at(0).at("id") == "Example.Arithmetic.Sum");
}

TEST_CASE("EditorExporter: can disable field sorting for raw editor order",
          "[unit][plugin][editor]") {
    EditorExportOptions options;
    options.sort_fields_by_display_order = false;

    auto result = export_editor_plugin(arithmetic_plugin_spec(), options);
    REQUIRE(result.ok());

    REQUIRE(result.payloads[0].schema.fields[0].id == "rhs");
    REQUIRE(first_field_id_from_payload_json(result.payloads[0].editor_json) == "rhs");
}

TEST_CASE("EditorExporter: validates required plugin and node identifiers",
          "[unit][plugin][editor]") {
    auto spec = arithmetic_plugin_spec();
    spec.plugin_id.clear();
    spec.name.clear();
    spec.version.clear();
    spec.abi_version.clear();
    spec.nodes[0].id.clear();
    spec.nodes[0].display_name.clear();

    auto result = validate_editor_plugin_spec(spec);

    REQUIRE_FALSE(result.ok());
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-PLUGIN-001"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-PLUGIN-002"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-PLUGIN-003"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-PLUGIN-004"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-NODE-002"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-NODE-004"));
}

TEST_CASE("EditorExporter: validates payload and field declarations", "[unit][plugin][editor]") {
    auto spec = arithmetic_plugin_spec();
    spec.payloads[0].schema_id.clear();
    spec.payloads[0].schema_version.clear();
    spec.payloads[0].fields[0].id.clear();
    spec.payloads[0].fields[0].type = contracts::PayloadValueType::kUnknown;
    spec.payloads[0].fields[0].min = 10.0;
    spec.payloads[0].fields[0].max = 1.0;
    spec.payloads[1].schema_id = spec.payloads[2].schema_id;

    auto result = validate_editor_plugin_spec(spec);

    REQUIRE_FALSE(result.ok());
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-PAYLOAD-002"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-PAYLOAD-004"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-PAYLOAD-003"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-FIELD-001"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-FIELD-003"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-FIELD-005"));
}

TEST_CASE("EditorExporter: validates duplicate fields and display order",
          "[unit][plugin][editor]") {
    auto spec = arithmetic_plugin_spec();
    spec.payloads[0].fields[1].id = spec.payloads[0].fields[0].id;
    spec.payloads[0].fields[1].display_order = spec.payloads[0].fields[0].display_order;

    auto result = validate_editor_plugin_spec(spec);

    REQUIRE_FALSE(result.ok());
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-FIELD-002"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-FIELD-004"));

    EditorExportOptions relaxed;
    relaxed.require_unique_display_order = false;
    auto relaxed_result = validate_editor_plugin_spec(spec, relaxed);
    REQUIRE_FALSE(has_diagnostic_code(relaxed_result, "OO-EDITOR-FIELD-004"));
    REQUIRE(has_diagnostic_code(relaxed_result, "OO-EDITOR-FIELD-002"));
}

TEST_CASE("EditorExporter: validates structural field groups", "[unit][plugin][editor][groups]") {
    auto spec = arithmetic_plugin_spec();
    EditorFieldGroupSpec first;
    first.path = "environment";
    first.parent_path = "missing";
    first.display_name = "Environment";
    first.display_order = 1;
    EditorFieldGroupSpec duplicate = first;
    duplicate.parent_path.clear();
    duplicate.display_name = "Duplicate";
    duplicate.display_order = 2;
    spec.payloads[0].groups = {first, duplicate};
    spec.payloads[0].fields[0].parent_path = "unknown";

    const auto result = validate_editor_plugin_spec(spec);
    REQUIRE_FALSE(result.ok());
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-GROUP-002"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-GROUP-003"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-FIELD-006"));
}

TEST_CASE("EditorExporter: validates missing schema references", "[unit][plugin][editor]") {
    auto spec = arithmetic_plugin_spec();
    spec.nodes[0].parameter_schema_ids = {"missing.parameter"};
    spec.nodes[0].input_schema_ids = {"missing.input"};
    spec.nodes[0].output_schema_ids = {"missing.output"};

    auto result = export_editor_plugin(spec);

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.manifest.plugin_id.empty());
    REQUIRE(has_diagnostic_code(result.validation, "OO-EDITOR-NODE-006"));
    REQUIRE(has_diagnostic_code(result.validation, "OO-EDITOR-NODE-007"));
    REQUIRE(has_diagnostic_code(result.validation, "OO-EDITOR-NODE-008"));
}

TEST_CASE("EditorExporter: validates empty payload fields and duplicate node ids",
          "[unit][plugin][editor]") {
    auto spec = arithmetic_plugin_spec();
    spec.payloads[0].fields.clear();
    spec.nodes.push_back(spec.nodes[0]);

    auto result = validate_editor_plugin_spec(spec);

    REQUIRE_FALSE(result.ok());
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-PAYLOAD-005"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-NODE-003"));
}

TEST_CASE("EditorExporter: validates empty payload and node lists", "[unit][plugin][editor]") {
    auto spec = arithmetic_plugin_spec();
    spec.payloads.clear();
    spec.nodes.clear();

    auto result = validate_editor_plugin_spec(spec);

    REQUIRE_FALSE(result.ok());
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-PAYLOAD-001"));
    REQUIRE(has_diagnostic_code(result, "OO-EDITOR-NODE-001"));
}

TEST_CASE("EditorExporter: defaults omitted node modes and preserves parameter schemas",
          "[unit][plugin][editor]") {
    auto spec = arithmetic_plugin_spec();
    spec.nodes[0].parameter_schema_ids = {"example.arithmetic.fixed_increment.v1"};
    spec.nodes[0].input_modes.clear();
    spec.nodes[0].streaming_modes.clear();

    auto result = export_editor_plugin(spec);

    REQUIRE(result.ok());
    REQUIRE(result.manifest.nodes[0].parameter_schemas.size() == 1);
    REQUIRE(result.manifest.nodes[0].input_modes.size() == 1);
    REQUIRE(result.manifest.nodes[0].input_modes[0] == InputMode::kMemory);
    REQUIRE(result.manifest.nodes[0].streaming_modes.size() == 1);
    REQUIRE(result.manifest.nodes[0].streaming_modes[0] == StreamingMode::kNone);

    auto manifest_json = nlohmann::json::parse(result.manifest_json);
    REQUIRE(manifest_json.at("nodes").at(0).at("parameter_schemas").at(0) ==
            "example.arithmetic.fixed_increment.v1");
    REQUIRE(manifest_json.at("nodes").at(0).at("input_modes").size() == 1);
    REQUIRE(manifest_json.at("nodes").at(0).at("streaming_modes").size() == 1);
}

TEST_CASE("EditorExporter: payload export can omit editor-only metadata",
          "[unit][plugin][editor]") {
    EditorExportOptions options;
    options.include_editor_metadata = false;

    auto json_text = export_editor_payload_json(sum_request_payload(), options);
    auto parsed = nlohmann::json::parse(json_text);

    REQUIRE(parsed.at("fields").at(0).contains("display_order"));
    REQUIRE_FALSE(parsed.at("fields").at(0).contains("editor"));
}
