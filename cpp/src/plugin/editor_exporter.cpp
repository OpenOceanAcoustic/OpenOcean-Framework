#include "openocean/plugin/editor_exporter.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <set>
#include <unordered_set>

namespace openocean::plugin {

namespace {

using OrderedJson = nlohmann::ordered_json;

void add_error(contracts::ContractValidationResult& result, std::string code, std::string message,
               std::string field_path, std::string suggestion = {}) {
    result.add_error(std::move(code), std::move(message), std::move(field_path),
                     std::move(suggestion));
}

std::vector<EditorFieldSpec> ordered_fields(const EditorPayloadSpec& spec,
                                            const EditorExportOptions& options) {
    std::vector<EditorFieldSpec> fields = spec.fields;
    if (!options.sort_fields_by_display_order) return fields;

    std::stable_sort(fields.begin(), fields.end(),
                     [](const EditorFieldSpec& lhs, const EditorFieldSpec& rhs) {
                         return lhs.display_order < rhs.display_order;
                     });
    return fields;
}  // LCOV_EXCL_LINE

contracts::FieldSchema to_field_schema(const EditorFieldSpec& spec) {
    contracts::FieldSchema field;
    field.id = spec.id;
    field.type = spec.type;
    field.required = spec.required;
    field.default_value = spec.default_value;
    field.default_value_object = spec.default_value_object;
    auto default_result = field.resolved_default();
    if (default_result.ok()) {
        field.default_value_object = std::move(default_result).value();
        field.default_value.clear();
    }
    field.unit = spec.unit;
    field.min = spec.min;
    field.max = spec.max;
    field.enum_values = spec.enum_values;
    field.shape = spec.shape;
    field.semantic_tags = spec.semantic_tags;
    field.description = spec.description;
    return field;
}  // LCOV_EXCL_LINE

}  // namespace

std::string_view to_string(EditorFieldImportance importance) noexcept {
    switch (importance) {
        case EditorFieldImportance::kCritical:
            return "critical";
        case EditorFieldImportance::kPrimary:
            return "primary";
        case EditorFieldImportance::kNormal:
            return "normal";
        case EditorFieldImportance::kAdvanced:
            return "advanced";
        case EditorFieldImportance::kHidden:
            return "hidden";
    }
    return "normal";
}

EditorFieldImportance editor_field_importance_from_string(std::string_view text) noexcept {
    if (text == "critical") return EditorFieldImportance::kCritical;
    if (text == "primary") return EditorFieldImportance::kPrimary;
    if (text == "advanced") return EditorFieldImportance::kAdvanced;
    if (text == "hidden") return EditorFieldImportance::kHidden;
    return EditorFieldImportance::kNormal;
}

std::string_view to_string(EditorGroupExpansion expansion) noexcept {
    switch (expansion) {
        case EditorGroupExpansion::kExpanded:
            return "expanded";
        case EditorGroupExpansion::kCollapsed:
            return "collapsed";
        case EditorGroupExpansion::kAuto:
            return "auto";
    }
    return "auto";
}

EditorGroupExpansion editor_group_expansion_from_string(std::string_view text) noexcept {
    if (text == "expanded") return EditorGroupExpansion::kExpanded;
    if (text == "collapsed") return EditorGroupExpansion::kCollapsed;
    return EditorGroupExpansion::kAuto;
}

namespace {

OrderedJson field_to_editor_json(const EditorFieldSpec& field, const EditorExportOptions& options) {
    OrderedJson j;
    j["id"] = field.id;
    j["display_name"] = field.display_name;
    j["display_order"] = field.display_order;
    j["type"] = std::string(contracts::to_string(field.type));
    j["required"] = field.required;
    auto default_result = editor_field_default_object(field);
    if (!default_result.ok()) throw std::invalid_argument(default_result.status().message());
    if (default_result.value()) j["default_value_object"] = *default_result.value();
    j["unit"] = field.unit;
    if (field.min) j["min"] = *field.min;
    if (field.max) j["max"] = *field.max;
    j["enum_values"] = field.enum_values;
    j["shape"] = field.shape;
    j["semantic_tags"] = field.semantic_tags;
    j["description"] = field.description;
    if (options.include_editor_metadata) {
        j["editor"] =
            OrderedJson{{"display_order", field.display_order},
                        {"display_name", field.display_name},
                        {"group", field.group},
                        {"parent_path", field.parent_path},
                        {"visibility", field.visibility.empty() ? "normal" : field.visibility},
                        {"importance", std::string(to_string(field.importance))},
                        {"widget", field.widget},
                        {"connectable", field.connectable}};
    }
    return j;
}

OrderedJson group_to_editor_json(const EditorFieldGroupSpec& group) {
    return OrderedJson{
        {"path", group.path},
        {"parent_path", group.parent_path},
        {"display_name", group.display_name},
        {"display_order", group.display_order},
        {"description", group.description},
        {"editor", OrderedJson{{"importance", std::string(to_string(group.importance))},
                               {"expansion", std::string(to_string(group.expansion))}}}};
}

OrderedJson payload_to_editor_json(const EditorPayloadSpec& spec,
                                   const EditorExportOptions& options) {
    OrderedJson j;
    j["schema_id"] = spec.schema_id;
    j["schema_version"] = spec.schema_version;
    if (!spec.contract_package_closure.empty())
        j["contract_package_closure"] = spec.contract_package_closure;
    j["description"] = spec.description;
    j["fields"] = OrderedJson::array();
    j["groups"] = OrderedJson::array();
    for (const auto& group : spec.groups) {
        j["groups"].push_back(group_to_editor_json(group));
    }
    for (const auto& field : ordered_fields(spec, options)) {
        j["fields"].push_back(field_to_editor_json(field, options));
    }
    return j;
}  // LCOV_EXCL_LINE

OrderedJson runtime_requirement_to_json(const RuntimeRequirement& requirement) {
    OrderedJson j;
    j["name"] = requirement.name;
    j["version_constraint"] = requirement.version_constraint;
    return j;
}  // LCOV_EXCL_LINE

OrderedJson node_to_editor_json(const NodeManifest& node) {
    OrderedJson j;
    j["id"] = node.id;
    j["display_name"] = node.display_name;
    j["parameter_schemas"] = node.parameter_schemas;
    j["input_schemas"] = node.input_schemas;
    j["output_schemas"] = node.output_schemas;
    if (!node.input_ports.empty()) j["input_ports"] = nlohmann::json(node.input_ports);
    if (!node.output_ports.empty()) j["output_ports"] = nlohmann::json(node.output_ports);
    j["input_modes"] = OrderedJson::array();
    for (auto mode : node.input_modes) {
        j["input_modes"].push_back(std::string(to_string(mode)));
    }
    j["streaming_modes"] = OrderedJson::array();
    for (auto mode : node.streaming_modes) {
        j["streaming_modes"].push_back(std::string(to_string(mode)));
    }
    return j;
}  // LCOV_EXCL_LINE

std::string manifest_to_editor_json(const PluginManifest& manifest) {
    OrderedJson j;
    j["plugin_id"] = manifest.plugin_id;
    j["name"] = manifest.name;
    j["version"] = manifest.version;
    j["abi_version"] = manifest.abi_version;
    j["runtime_requirements"] = OrderedJson::array();
    for (const auto& requirement : manifest.runtime_requirements) {
        j["runtime_requirements"].push_back(runtime_requirement_to_json(requirement));
    }
    j["nodes"] = OrderedJson::array();
    for (const auto& node : manifest.nodes) {
        j["nodes"].push_back(node_to_editor_json(node));
    }
    return j.dump();
}

bool has_schema_id(const std::unordered_set<std::string>& schema_ids,
                   const std::string& schema_id) {
    return schema_ids.find(schema_id) != schema_ids.end();
}

void validate_payload_specs(const EditorPluginSpec& spec, const EditorExportOptions& options,
                            contracts::ContractValidationResult& result,
                            std::unordered_set<std::string>& schema_ids) {
    if (spec.payloads.empty()) {
        add_error(result, "OO-EDITOR-PAYLOAD-001",
                  "editor plugin spec must declare at least one payload schema", "payloads",
                  "Add one payload schema before exporting plugin manifests.");
    }

    for (std::size_t payload_index = 0; payload_index < spec.payloads.size(); ++payload_index) {
        const auto& payload = spec.payloads[payload_index];
        const auto payload_path = "payloads[" + std::to_string(payload_index) + "]";

        if (payload.schema_id.empty()) {
            add_error(result, "OO-EDITOR-PAYLOAD-002", "payload schema_id is required",
                      payload_path + ".schema_id",
                      "Use a stable schema id such as example.arithmetic.sum_request.v1.");
        } else if (!schema_ids.insert(payload.schema_id).second) {
            add_error(result, "OO-EDITOR-PAYLOAD-003",
                      "duplicate payload schema_id: " + payload.schema_id,
                      payload_path + ".schema_id",
                      "Each editor payload schema id must be unique in one export package.");
        }

        if (payload.schema_version.empty()) {
            add_error(result, "OO-EDITOR-PAYLOAD-004", "payload schema_version is required",
                      payload_path + ".schema_version",
                      "Declare a schema version so cache and RunSnapshot can record it.");
        }
        if (payload.fields.empty()) {
            add_error(result, "OO-EDITOR-PAYLOAD-005", "payload must declare at least one field",
                      payload_path + ".fields",
                      "Add fields or use an explicit empty-object payload schema.");
        }

        std::set<std::string> field_ids;
        std::set<std::size_t> display_orders;
        std::set<std::string> group_paths;
        for (std::size_t group_index = 0; group_index < payload.groups.size(); ++group_index) {
            const auto& group = payload.groups[group_index];
            const auto group_path = payload_path + ".groups[" + std::to_string(group_index) + "]";
            if (group.path.empty() || group.path.front() == '.' || group.path.back() == '.' ||
                group.path.find("..") != std::string::npos ||
                group.path.find('\0') != std::string::npos) {
                add_error(result, "OO-EDITOR-GROUP-001", "field group path is invalid",
                          group_path + ".path",
                          "Use a non-empty dot path without empty segments or NUL bytes.");
            } else if (!group_paths.insert(group.path).second) {
                add_error(result, "OO-EDITOR-GROUP-002",
                          "duplicate field group path: " + group.path, group_path + ".path",
                          "Each structural group path must be unique.");
            }
        }
        for (std::size_t group_index = 0; group_index < payload.groups.size(); ++group_index) {
            const auto& group = payload.groups[group_index];
            if (!group.parent_path.empty() &&
                group_paths.find(group.parent_path) == group_paths.end()) {
                add_error(result, "OO-EDITOR-GROUP-003",
                          "field group parent path does not exist: " + group.parent_path,
                          payload_path + ".groups[" + std::to_string(group_index) + "].parent_path",
                          "Declare the parent structural group in the same payload.");
            }
        }
        for (std::size_t field_index = 0; field_index < payload.fields.size(); ++field_index) {
            const auto& field = payload.fields[field_index];
            const auto field_path = payload_path + ".fields[" + std::to_string(field_index) + "]";
            if (field.id.empty()) {
                add_error(result, "OO-EDITOR-FIELD-001", "field id is required", field_path + ".id",
                          "Give every exported field a stable id.");
            } else if (!field_ids.insert(field.id).second) {
                add_error(result, "OO-EDITOR-FIELD-002", "duplicate field id: " + field.id,
                          field_path + ".id",
                          "Field ids must be unique inside one payload schema.");
            }
            if (field.type == contracts::PayloadValueType::kUnknown) {
                add_error(result, "OO-EDITOR-FIELD-003", "field type is unknown",
                          field_path + ".type", "Choose a supported payload field type.");
            }
            if (options.require_unique_display_order &&
                !display_orders.insert(field.display_order).second) {
                add_error(result, "OO-EDITOR-FIELD-004", "duplicate field display_order",
                          field_path + ".display_order",
                          "Use unique display_order values to keep editor exports stable.");
            }
            if (field.min && field.max && *field.min > *field.max) {
                add_error(result, "OO-EDITOR-FIELD-005", "field min is greater than max",
                          field_path, "Fix the numeric range before exporting.");
            }
            if (!field.parent_path.empty() &&
                group_paths.find(field.parent_path) == group_paths.end()) {
                add_error(result, "OO-EDITOR-FIELD-006",
                          "field parent_path does not reference a declared group",
                          field_path + ".parent_path",
                          "Use a declared structural group path or leave parent_path empty.");
            }
        }
    }
}

void validate_node_specs(const EditorPluginSpec& spec,
                         const std::unordered_set<std::string>& schema_ids,
                         contracts::ContractValidationResult& result) {
    if (spec.nodes.empty()) {
        add_error(result, "OO-EDITOR-NODE-001", "editor plugin spec must declare at least one node",
                  "nodes", "Add one node before exporting a plugin manifest.");
    }

    std::set<std::string> node_ids;
    for (std::size_t node_index = 0; node_index < spec.nodes.size(); ++node_index) {
        const auto& node = spec.nodes[node_index];
        const auto node_path = "nodes[" + std::to_string(node_index) + "]";

        if (node.id.empty()) {
            add_error(result, "OO-EDITOR-NODE-002", "node id is required", node_path + ".id",
                      "Provide a stable node id used by Blueprint Graph.");
        } else if (!node_ids.insert(node.id).second) {
            add_error(result, "OO-EDITOR-NODE-003", "duplicate node id: " + node.id,
                      node_path + ".id", "Node ids must be unique in one exported plugin.");
        }
        if (node.display_name.empty()) {
            add_error(result, "OO-EDITOR-NODE-004", "node display_name is required",
                      node_path + ".display_name",
                      "Provide a human-readable display name for the editor.");
        }
        auto validate_refs = [&](const std::vector<std::string>& refs, std::string_view list_name,
                                 std::string_view code) {
            for (std::size_t ref_index = 0; ref_index < refs.size(); ++ref_index) {
                const auto& ref = refs[ref_index];
                if (!has_schema_id(schema_ids, ref)) {
                    add_error(result, std::string(code),
                              "node references a payload schema that is not exported: " + ref,
                              node_path + "." + std::string(list_name) + "[" +
                                  std::to_string(ref_index) + "]",
                              "Add the payload schema to EditorPluginSpec::payloads or fix the "
                              "node reference.");
                }
            }
        };

        auto validate_ports = [&](const std::vector<EditorPortSpec>& ports,
                                  const std::vector<std::string>& refs) {
            std::set<std::string> ids;
            for (const auto& port : ports) {
                const auto payload = std::find_if(
                    spec.payloads.begin(), spec.payloads.end(),
                    [&](const auto& candidate) { return candidate.schema_id == port.schema_id; });
                if (port.id.empty() || !ids.insert(port.id).second ||
                    payload == spec.payloads.end() ||
                    payload->schema_version != port.schema_version ||
                    std::find(refs.begin(), refs.end(), port.schema_id) == refs.end()) {
                    add_error(result, "OO-EDITOR-PORT-001", "invalid or ambiguous contract port",
                              node_path + ".ports." + port.id,
                              "Declare unique port ids and the exact exported schema version.");
                }
            }
        };
        validate_ports(node.input_ports, node.input_schema_ids);
        validate_ports(node.output_ports, node.output_schema_ids);

        validate_refs(node.parameter_schema_ids, "parameter_schema_ids", "OO-EDITOR-NODE-006");
        validate_refs(node.input_schema_ids, "input_schema_ids", "OO-EDITOR-NODE-007");
        validate_refs(node.output_schema_ids, "output_schema_ids", "OO-EDITOR-NODE-008");
    }
}

NodeManifest to_node_manifest(const EditorNodeSpec& spec) {
    NodeManifest node;
    node.id = spec.id;
    node.display_name = spec.display_name;
    node.parameter_schemas = spec.parameter_schema_ids;
    node.input_schemas = spec.input_schema_ids;
    node.output_schemas = spec.output_schema_ids;
    node.input_ports = spec.input_ports;
    node.output_ports = spec.output_ports;
    node.input_modes =
        spec.input_modes.empty() ? std::vector<InputMode>{InputMode::kMemory} : spec.input_modes;
    node.streaming_modes = spec.streaming_modes.empty()
                               ? std::vector<StreamingMode>{StreamingMode::kNone}
                               : spec.streaming_modes;
    return node;
}  // LCOV_EXCL_LINE

}  // namespace

contracts::PayloadSchema export_editor_payload_schema(const EditorPayloadSpec& spec,
                                                      const EditorExportOptions& options) {
    contracts::PayloadSchema schema;
    schema.schema_id = spec.schema_id;
    schema.schema_version = spec.schema_version;
    schema.contract_package_closure = spec.contract_package_closure;
    schema.description = spec.description;
    for (const auto& field : ordered_fields(spec, options)) {
        schema.fields.push_back(to_field_schema(field));
    }
    return schema;
}  // LCOV_EXCL_LINE

std::string export_editor_payload_json(const EditorPayloadSpec& spec,
                                       const EditorExportOptions& options) {
    return payload_to_editor_json(spec, options).dump();
}

contracts::ContractValidationResult validate_editor_plugin_spec(
    const EditorPluginSpec& spec, const EditorExportOptions& options) {
    contracts::ContractValidationResult result;
    if (spec.plugin_id.empty()) {
        add_error(result, "OO-EDITOR-PLUGIN-001", "plugin_id is required", "plugin_id",
                  "Use a stable reverse-DNS or project-scoped plugin id.");
    }
    if (spec.name.empty()) {
        add_error(result, "OO-EDITOR-PLUGIN-002", "plugin name is required", "name",
                  "Provide a human-readable plugin name.");
    }
    if (spec.version.empty()) {
        add_error(result, "OO-EDITOR-PLUGIN-003", "plugin version is required", "version",
                  "Declare a plugin version so cache and RunSnapshot can record plugin facts.");
    }
    if (spec.abi_version.empty()) {
        add_error(result, "OO-EDITOR-PLUGIN-004", "abi_version is required", "abi_version",
                  "Declare the OpenOcean plugin ABI expected by generated stubs.");
    }

    std::unordered_set<std::string> schema_ids;
    validate_payload_specs(spec, options, result, schema_ids);
    validate_node_specs(spec, schema_ids, result);
    return result;
}

EditorExportResult export_editor_plugin(const EditorPluginSpec& spec,
                                        const EditorExportOptions& options) {
    EditorExportResult result;
    result.validation = validate_editor_plugin_spec(spec, options);
    if (!result.validation.ok()) return result;

    result.manifest.plugin_id = spec.plugin_id;
    result.manifest.name = spec.name;
    result.manifest.version = spec.version;
    result.manifest.abi_version = spec.abi_version;
    result.manifest.runtime_requirements = spec.runtime_requirements;

    for (const auto& node : spec.nodes) {
        result.manifest.nodes.push_back(to_node_manifest(node));
    }
    for (const auto& payload : spec.payloads) {
        EditorPayloadExport exported;
        exported.schema = export_editor_payload_schema(payload, options);
        exported.editor_object = payload_to_editor_json(payload, options);
        exported.editor_json = exported.editor_object->dump();
        result.payloads.push_back(std::move(exported));
    }
    result.manifest_json = manifest_to_editor_json(result.manifest);
    return result;
}  // LCOV_EXCL_LINE

}  // namespace openocean::plugin
