#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "manifest.hpp"
#include "openocean/contracts/payload_schema.hpp"

namespace openocean::plugin {

enum class EditorFieldImportance {
    kCritical = 0,
    kPrimary,
    kNormal,
    kAdvanced,
    kHidden,
};

[[nodiscard]] std::string_view to_string(EditorFieldImportance importance) noexcept;
[[nodiscard]] EditorFieldImportance editor_field_importance_from_string(
    std::string_view text) noexcept;

enum class EditorGroupExpansion {
    kAuto = 0,
    kExpanded,
    kCollapsed,
};

[[nodiscard]] std::string_view to_string(EditorGroupExpansion expansion) noexcept;
[[nodiscard]] EditorGroupExpansion editor_group_expansion_from_string(
    std::string_view text) noexcept;

struct EditorFieldGroupSpec {
    std::string path;
    std::string parent_path;
    std::string display_name;
    std::size_t display_order = 0;
    EditorFieldImportance importance = EditorFieldImportance::kNormal;
    EditorGroupExpansion expansion = EditorGroupExpansion::kAuto;
    std::string description;
};

struct EditorFieldSpec {
    std::string id;
    std::string display_name;
    contracts::PayloadValueType type = contracts::PayloadValueType::kUnknown;
    bool required = false;
    std::string default_value;
    std::string unit;
    std::optional<double> min;
    std::optional<double> max;
    std::vector<std::string> enum_values;
    std::vector<int> shape;
    std::vector<std::string> semantic_tags;
    std::string description;
    std::size_t display_order = 0;
    std::string group;
    std::string parent_path;
    std::string visibility = "normal";
    EditorFieldImportance importance = EditorFieldImportance::kNormal;
    std::string widget;
    bool connectable = true;
    std::optional<nlohmann::json> default_value_object{};
};

[[nodiscard]] inline Result<std::optional<nlohmann::json>> editor_field_default_object(
    const EditorFieldSpec& field) {
    contracts::FieldSchema schema;
    schema.type = field.type;
    schema.default_value = field.default_value;
    schema.default_value_object = field.default_value_object;
    return schema.resolved_default();
}

struct EditorPayloadSpec {
    std::string schema_id;
    std::string schema_version;
    std::string description;
    std::vector<EditorFieldSpec> fields;
    std::vector<EditorFieldGroupSpec> groups;
    std::vector<std::string> contract_package_closure{};
};

using EditorPortSpec = ManifestPortSpec;

struct EditorNodeSpec {
    std::string id;
    std::string display_name;
    std::vector<std::string> parameter_schema_ids;
    std::vector<std::string> input_schema_ids;
    std::vector<std::string> output_schema_ids;
    std::vector<InputMode> input_modes{InputMode::kMemory};
    std::vector<StreamingMode> streaming_modes{StreamingMode::kNone};
    std::vector<EditorPortSpec> input_ports{};
    std::vector<EditorPortSpec> output_ports{};
    // Authoring-only collection, merged into plugin payloads by the SDK builder.
    std::vector<EditorPayloadSpec> contract_payloads{};
};

struct EditorPluginSpec {
    std::string plugin_id;
    std::string name;
    std::string version;
    std::string abi_version = "m14";
    std::vector<RuntimeRequirement> runtime_requirements;
    std::vector<EditorPayloadSpec> payloads;
    std::vector<EditorNodeSpec> nodes;
};

struct EditorExportOptions {
    bool sort_fields_by_display_order = true;
    bool require_unique_display_order = true;
    bool include_editor_metadata = true;
};

struct EditorPayloadExport {
    contracts::PayloadSchema schema;
    std::string editor_json;  // Legacy external text view.
    std::optional<nlohmann::ordered_json> editor_object{};
};

struct EditorExportResult {
    contracts::ContractValidationResult validation;
    PluginManifest manifest;
    std::string manifest_json;
    std::vector<EditorPayloadExport> payloads;

    [[nodiscard]] bool ok() const noexcept { return validation.ok(); }
};

[[nodiscard]] contracts::ContractValidationResult validate_editor_plugin_spec(
    const EditorPluginSpec& spec, const EditorExportOptions& options = {});

[[nodiscard]] EditorExportResult export_editor_plugin(const EditorPluginSpec& spec,
                                                      const EditorExportOptions& options = {});

[[nodiscard]] contracts::PayloadSchema export_editor_payload_schema(
    const EditorPayloadSpec& spec, const EditorExportOptions& options = {});

[[nodiscard]] std::string export_editor_payload_json(const EditorPayloadSpec& spec,
                                                     const EditorExportOptions& options = {});

}  // namespace openocean::plugin
