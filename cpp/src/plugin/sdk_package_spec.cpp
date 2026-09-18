#include "sdk_package_spec.hpp"

#include <algorithm>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>
#include <utility>

#include "openocean/io/json.hpp"
#include "openocean/io/path_encoding.hpp"
#include "openocean/plugin/sdk.hpp"
#include "sdk_diagnostics.hpp"
#include "sdk_files.hpp"

namespace openocean::plugin {
using OrderedJson = nlohmann::ordered_json;
namespace sdk_detail {}
using namespace sdk_detail;

namespace sdk_detail {
[[nodiscard]] bool valid_digest(std::string_view value) noexcept {
    if (value.starts_with("xxh256:")) value.remove_prefix(7U);
    return value.size() == 64U && std::all_of(value.begin(), value.end(), [](char ch) {
               return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
           });
}
[[nodiscard]] std::optional<std::string> runtime_path_key(std::string_view value) {
    const auto path = io::path_from_utf8(value);
    if (unsafe_relative_path(path) || !value.starts_with("runtime/") ||
        value.find('\\') != std::string_view::npos || value.find(':') != std::string_view::npos ||
        value != rel_string(path.lexically_normal()))
        return std::nullopt;
    std::string key(value);
    std::transform(key.begin(), key.end(), key.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return key;
}
[[nodiscard]] OrderedJson composite_binding_json(const CompositePublicPortBinding& binding) {
    OrderedJson value{{"public_pin_id", binding.public_pin_id},
                      {"direction", owned(to_string(binding.direction))},
                      {"kind", owned(to_string(binding.kind))},
                      {"schema_id", binding.schema_id},
                      {"type_id", binding.type_id},
                      {"internal_asset_id", binding.internal_asset_id},
                      {"internal_node_id", binding.internal_node_id},
                      {"internal_pin_id", binding.internal_pin_id}};
    if (binding.path && !binding.field_path.empty())
        throw std::invalid_argument("composite binding has both path and legacy field_path");
    auto path = binding.path ? Result<core::FieldPath>::Ok(*binding.path)
                             : core::FieldPath::parse_legacy_dot(binding.field_path);
    if (!path.ok()) throw std::invalid_argument(path.status().message());
    value["path"] = path.value().to_json();
    return value;
}
[[nodiscard]] CompositePublicPortBinding composite_binding_from_json(const OrderedJson& json) {
    CompositePublicPortBinding binding;
    binding.public_pin_id = json.value("public_pin_id", "");
    binding.direction = composite_port_direction_from_string(json.value("direction", ""));
    binding.kind = composite_port_kind_from_string(json.value("kind", ""));
    binding.schema_id = json.value("schema_id", "");
    binding.type_id = json.value("type_id", "");
    binding.internal_asset_id = json.value("internal_asset_id", "");
    binding.internal_node_id = json.value("internal_node_id", "");
    binding.internal_pin_id = json.value("internal_pin_id", "");
    binding.field_path = json.value("field_path", "");
    if (json.contains("path") && !binding.field_path.empty())
        throw std::invalid_argument("composite binding has both path and legacy field_path");
    auto path = json.contains("path") ? core::FieldPath::from_json(json.at("path"))
                                      : core::FieldPath::parse_legacy_dot(binding.field_path);
    if (!path.ok()) throw std::invalid_argument(path.status().message());
    binding.path = std::move(path).value();
    binding.field_path.clear();
    return binding;
}
[[nodiscard]] OrderedJson dependency_json(const PluginDependencySpec& dependency) {
    return OrderedJson{{"plugin_id", dependency.plugin_id},
                       {"version", dependency.version},
                       {"package_digest", dependency.package_digest},
                       {"interface_hash", dependency.interface_hash}};
}
[[nodiscard]] PluginDependencySpec dependency_from_json(const OrderedJson& json) {
    return PluginDependencySpec{json.value("plugin_id", ""), json.value("version", ""),
                                json.value("package_digest", ""), json.value("interface_hash", "")};
}
[[nodiscard]] OrderedJson composite_asset_json(const CompositeAssetSpec& asset) {
    return OrderedJson{{"asset_path", asset.asset_path},
                       {"asset_id", asset.asset_id},
                       {"asset_type", asset.asset_type},
                       {"content_digest", asset.content_digest},
                       {"execution_digest", asset.execution_digest}};
}
[[nodiscard]] CompositeAssetSpec composite_asset_from_json(const OrderedJson& json) {
    return CompositeAssetSpec{json.value("asset_path", ""), json.value("asset_id", ""),
                              json.value("asset_type", ""), json.value("content_digest", ""),
                              json.value("execution_digest", "")};
}
[[nodiscard]] OrderedJson composite_program_json(const CompositeProgramSpec& composite) {
    OrderedJson json{{"root_asset_path", composite.root_asset_path},
                     {"root_asset_id", composite.root_asset_id},
                     {"content_digest", composite.content_digest},
                     {"execution_digest", composite.execution_digest},
                     {"max_call_depth", composite.max_call_depth},
                     {"assets", OrderedJson::array()},
                     {"public_bindings", OrderedJson::array()},
                     {"dependencies", OrderedJson::array()}};
    for (const auto& asset : composite.assets) {
        json["assets"].push_back(composite_asset_json(asset));
    }
    for (const auto& binding : composite.public_bindings) {
        json["public_bindings"].push_back(composite_binding_json(binding));
    }
    for (const auto& dependency : composite.dependencies) {
        json["dependencies"].push_back(dependency_json(dependency));
    }
    return json;
}
[[nodiscard]] CompositeProgramSpec composite_program_from_json(const OrderedJson& json) {
    CompositeProgramSpec composite;
    composite.root_asset_path = json.value("root_asset_path", "");
    composite.root_asset_id = json.value("root_asset_id", "");
    composite.content_digest = json.value("content_digest", "");
    composite.execution_digest = json.value("execution_digest", "");
    composite.max_call_depth = json.value("max_call_depth", std::uint32_t{64});
    for (const auto& item : json.value("assets", OrderedJson::array())) {
        composite.assets.push_back(composite_asset_from_json(item));
    }
    for (const auto& item : json.value("public_bindings", OrderedJson::array())) {
        composite.public_bindings.push_back(composite_binding_from_json(item));
    }
    for (const auto& item : json.value("dependencies", OrderedJson::array())) {
        composite.dependencies.push_back(dependency_from_json(item));
    }
    return composite;
}
[[nodiscard]] OrderedJson package_field_json(const EditorFieldSpec& field) {
    OrderedJson json{{"id", field.id},
                     {"display_name", field.display_name},
                     {"type", owned(contracts::to_string(field.type))},
                     {"required", field.required},
                     {"unit", field.unit},
                     {"enum_values", field.enum_values},
                     {"shape", field.shape},
                     {"semantic_tags", field.semantic_tags},
                     {"description", field.description},
                     {"display_order", field.display_order},
                     {"group", field.group},
                     {"parent_path", field.parent_path},
                     {"visibility", field.visibility},
                     {"importance", std::string(to_string(field.importance))},
                     {"widget", field.widget},
                     {"connectable", field.connectable}};
    auto default_result = editor_field_default_object(field);
    if (!default_result.ok()) throw std::invalid_argument(default_result.status().message());
    if (default_result.value()) json["default_value_object"] = *default_result.value();
    json["min"] = field.min.has_value() ? OrderedJson(*field.min) : OrderedJson(nullptr);
    json["max"] = field.max.has_value() ? OrderedJson(*field.max) : OrderedJson(nullptr);
    return json;
}
[[nodiscard]] EditorFieldSpec package_field_from_json(const OrderedJson& json) {
    EditorFieldSpec field;
    field.id = json.value("id", "");
    field.display_name = json.value("display_name", field.id);
    field.type = contracts::payload_value_type_from_string(json.value("type", ""));
    field.required = json.value("required", false);
    field.default_value = json.value("default_value", "");
    if (json.contains("default_value_object"))
        field.default_value_object = json.at("default_value_object");
    auto default_result = editor_field_default_object(field);
    if (!default_result.ok()) throw std::invalid_argument(default_result.status().message());
    field.default_value_object = std::move(default_result).value();
    field.default_value.clear();
    field.unit = json.value("unit", "");
    if (json.contains("min") && json["min"].is_number()) field.min = json["min"].get<double>();
    if (json.contains("max") && json["max"].is_number()) field.max = json["max"].get<double>();
    field.enum_values = json.value("enum_values", std::vector<std::string>{});
    field.shape = json.value("shape", std::vector<int>{});
    field.semantic_tags = json.value("semantic_tags", std::vector<std::string>{});
    field.description = json.value("description", "");
    field.display_order = json.value("display_order", std::size_t{0});
    field.group = json.value("group", "");
    field.parent_path = json.value("parent_path", "");
    field.visibility = json.value("visibility", "normal");
    field.importance =
        editor_field_importance_from_string(json.value("importance", field.visibility));
    field.widget = json.value("widget", "");
    field.connectable = json.value("connectable", true);
    return field;
}
[[nodiscard]] OrderedJson package_group_json(const EditorFieldGroupSpec& group) {
    return OrderedJson{{"path", group.path},
                       {"parent_path", group.parent_path},
                       {"display_name", group.display_name},
                       {"display_order", group.display_order},
                       {"importance", std::string(to_string(group.importance))},
                       {"expansion", std::string(to_string(group.expansion))},
                       {"description", group.description}};
}
[[nodiscard]] EditorFieldGroupSpec package_group_from_json(const OrderedJson& json) {
    EditorFieldGroupSpec group;
    group.path = json.value("path", "");
    group.parent_path = json.value("parent_path", "");
    group.display_name = json.value("display_name", group.path);
    group.display_order = json.value("display_order", std::size_t{0});
    group.importance = editor_field_importance_from_string(json.value("importance", "normal"));
    group.expansion = editor_group_expansion_from_string(json.value("expansion", "auto"));
    group.description = json.value("description", "");
    return group;
}
[[nodiscard]] OrderedJson editor_spec_json(const EditorPluginSpec& spec) {
    OrderedJson json{{"plugin_id", spec.plugin_id},
                     {"name", spec.name},
                     {"version", spec.version},
                     {"abi_version", spec.abi_version},
                     {"runtime_requirements", OrderedJson::array()},
                     {"payloads", OrderedJson::array()},
                     {"nodes", OrderedJson::array()}};
    for (const auto& requirement : spec.runtime_requirements) {
        json["runtime_requirements"].push_back(OrderedJson{
            {"name", requirement.name},
            {"version_constraint", requirement.version_constraint},
        });
    }
    for (const auto& payload : spec.payloads) {
        OrderedJson item{{"schema_id", payload.schema_id},
                         {"schema_version", payload.schema_version},
                         {"description", payload.description},
                         {"fields", OrderedJson::array()},
                         {"groups", OrderedJson::array()}};
        if (!payload.contract_package_closure.empty())
            item["contract_package_closure"] = payload.contract_package_closure;
        for (const auto& field : payload.fields)
            item["fields"].push_back(package_field_json(field));
        for (const auto& group : payload.groups)
            item["groups"].push_back(package_group_json(group));
        json["payloads"].push_back(std::move(item));
    }
    for (const auto& node : spec.nodes) {
        NodeManifest manifest;
        manifest.id = node.id;
        manifest.display_name = node.display_name;
        manifest.parameter_schemas = node.parameter_schema_ids;
        manifest.input_schemas = node.input_schema_ids;
        manifest.output_schemas = node.output_schema_ids;
        manifest.input_ports = node.input_ports;
        manifest.output_ports = node.output_ports;
        manifest.input_modes = node.input_modes;
        manifest.streaming_modes = node.streaming_modes;
        nlohmann::json node_json = manifest;
        json["nodes"].push_back(OrderedJson(node_json));
    }
    return json;
}
[[nodiscard]] EditorPluginSpec editor_spec_from_json(const OrderedJson& json) {
    EditorPluginSpec spec;
    spec.plugin_id = json.value("plugin_id", "");
    spec.name = json.value("name", "");
    spec.version = json.value("version", "");
    spec.abi_version = json.value("abi_version", "");
    for (const auto& requirement : json.value("runtime_requirements", OrderedJson::array())) {
        spec.runtime_requirements.push_back(RuntimeRequirement{
            requirement.value("name", ""),
            requirement.value("version_constraint", ""),
        });
    }
    for (const auto& item : json.value("payloads", OrderedJson::array())) {
        EditorPayloadSpec payload;
        payload.schema_id = item.value("schema_id", "");
        payload.schema_version = item.value("schema_version", "");
        payload.contract_package_closure =
            item.value("contract_package_closure", std::vector<std::string>{});
        payload.description = item.value("description", "");
        for (const auto& field : item.value("fields", OrderedJson::array())) {
            payload.fields.push_back(package_field_from_json(field));
        }
        for (const auto& group : item.value("groups", OrderedJson::array())) {
            payload.groups.push_back(package_group_from_json(group));
        }
        spec.payloads.push_back(std::move(payload));
    }
    for (const auto& item : json.value("nodes", OrderedJson::array())) {
        NodeManifest manifest = item.get<NodeManifest>();
        EditorNodeSpec node;
        node.id = manifest.id;
        node.display_name = manifest.display_name;
        node.parameter_schema_ids = manifest.parameter_schemas;
        node.input_schema_ids = manifest.input_schemas;
        node.output_schema_ids = manifest.output_schemas;
        node.input_ports = manifest.input_ports;
        node.output_ports = manifest.output_ports;
        node.input_modes = manifest.input_modes;
        node.streaming_modes = manifest.streaming_modes;
        spec.nodes.push_back(std::move(node));
    }
    return spec;
}
}  // namespace sdk_detail

contracts::ContractValidationResult validate_plugin_package_spec(const PluginPackageSpec& spec) {
    contracts::ContractValidationResult result;
    if (spec.format != kPluginPackageSpecFormat && spec.format != kPluginPackageSpecV2Format &&
        spec.format != kPluginPackageSpecV3Format) {
        add_error(result, "package_spec.format", "unsupported package spec format", "format");
    }
    result.merge(validate_editor_plugin_spec(spec.plugin.spec));
    const bool domain_contracts =
        std::any_of(spec.plugin.spec.payloads.begin(), spec.plugin.spec.payloads.end(),
                    [](const auto& payload) { return !payload.contract_package_closure.empty(); });
    const bool object_ports = std::any_of(
        spec.plugin.spec.nodes.begin(), spec.plugin.spec.nodes.end(),
        [](const auto& node) { return !node.input_ports.empty() || !node.output_ports.empty(); });
    if ((domain_contracts || object_ports ||
         spec.execution.kind == PackageExecutionKind::kPythonWorker) &&
        spec.format != kPluginPackageSpecV3Format)
        add_error(result, "package_spec.contract_capability",
                  "object ports and contract closures require package spec v3", "format");

    std::set<std::string> runtime_paths;
    bool has_entrypoint = spec.execution.runtime_files.empty();
    if (spec.execution.runtime_files.size() > 256U ||
        (spec.execution.kind == PackageExecutionKind::kBlueprintProgram &&
         !spec.execution.runtime_files.empty())) {
        add_error(result, "package_spec.runtime_files",
                  "Runtime closure must contain at most 256 files and belongs to process execution",
                  "execution.runtime_files");
    }
    for (const auto& file : spec.execution.runtime_files) {
        const auto key = runtime_path_key(file.relative_path);
        const bool valid_hash =
            (file.digest.starts_with("xxh256:") && valid_digest(file.digest)) ||
            (spec.format == kPluginPackageSpecV3Format && file.digest.starts_with("sha256:") &&
             valid_digest(std::string_view(file.digest).substr(7)));
        if (!key || !runtime_paths.insert(*key).second || !valid_hash) {
            add_error(
                result, "package_spec.runtime_file",
                "Runtime file requires a unique safe runtime path and canonical content digest",
                "execution.runtime_files");
        }
        has_entrypoint = has_entrypoint || file.relative_path == spec.execution.entrypoint;
    }
    if (!has_entrypoint)
        add_error(result, "package_spec.runtime_entrypoint",
                  "An explicit runtime closure must include the executable entrypoint",
                  "execution.runtime_files");

    if (spec.execution.kind == PackageExecutionKind::kPythonWorker &&
        (!spec.execution.entrypoint.starts_with("runtime/") ||
         std::filesystem::path(spec.execution.entrypoint).extension() != ".py"))
        add_error(result, "package_spec.python_entrypoint",
                  "Python worker requires a runtime/*.py entrypoint", "execution.entrypoint");
    if (spec.execution.kind == PackageExecutionKind::kUnknown) {
        add_error(result, "package_spec.execution_kind", "execution kind is required",
                  "execution.kind");
    }
    if (spec.execution.kind != PackageExecutionKind::kBlueprintProgram) {
        const std::filesystem::path entrypoint(spec.execution.entrypoint);
        if (unsafe_relative_path(entrypoint)) {
            add_error(result, "package_spec.entrypoint",
                      "entrypoint must be a safe package-relative path", "execution.entrypoint");
        }
        if (spec.execution.composite.has_value()) {
            add_error(result, "package_spec.composite_execution",
                      "only blueprint_program execution may declare a composite program",
                      "execution.composite");
        }
    } else {
        if (spec.format != kPluginPackageSpecV2Format &&
            spec.format != kPluginPackageSpecV3Format) {
            add_error(result, "package_spec.composite_format",
                      "blueprint_program requires package spec v2", "format");
        }
        if (!spec.execution.entrypoint.empty()) {
            add_error(result, "package_spec.composite_entrypoint",
                      "blueprint_program must not declare a process entrypoint",
                      "execution.entrypoint");
        }
        if (!spec.execution.composite.has_value()) {
            add_error(result, "package_spec.composite_missing",
                      "blueprint_program requires a composite program contract",
                      "execution.composite");
        } else {
            const auto& composite = *spec.execution.composite;
            const std::filesystem::path asset_path(composite.root_asset_path);
            if (unsafe_relative_path(asset_path) || asset_path.extension() != ".json" ||
                !composite.root_asset_path.ends_with(".oobp.json")) {
                add_error(result, "package_spec.composite_asset_path",
                          "composite root asset must be a safe .oobp.json package path",
                          "execution.composite.root_asset_path");
            }
            if (composite.root_asset_id.empty() || contains_nul(composite.root_asset_id)) {
                add_error(result, "package_spec.composite_asset_id",
                          "composite root asset id is required",
                          "execution.composite.root_asset_id");
            }
            if (!valid_digest(composite.content_digest) ||
                !valid_digest(composite.execution_digest)) {
                add_error(result, "package_spec.composite_digest",
                          "composite content and execution digests must be canonical hashes",
                          "execution.composite");
            }
            if (composite.max_call_depth == 0U || composite.max_call_depth > 64U) {
                add_error(result, "package_spec.composite_call_depth",
                          "composite max_call_depth must be between 1 and 64",
                          "execution.composite.max_call_depth");
            }

            std::set<std::string> asset_paths;
            std::set<std::string> asset_ids;
            bool root_declared = composite.assets.empty();
            for (std::size_t index = 0; index < composite.assets.size(); ++index) {
                const auto& asset = composite.assets[index];
                const auto path = "execution.composite.assets[" + std::to_string(index) + "]";
                const std::filesystem::path package_path(asset.asset_path);
                if (unsafe_relative_path(package_path) ||
                    !asset.asset_path.ends_with(".oobp.json")) {
                    add_error(result, "package_spec.composite_asset_path",
                              "composite asset must use a safe .oobp.json package path",
                              path + ".asset_path");
                }
                if (asset.asset_id.empty() || contains_nul(asset.asset_id) ||
                    (asset.asset_type != "workflow_blueprint" &&
                     asset.asset_type != "function_blueprint" &&
                     asset.asset_type != "blueprint_interface")) {
                    add_error(result, "package_spec.composite_asset",
                              "composite asset identity or type is invalid", path);
                }
                if (!valid_digest(asset.content_digest) || !valid_digest(asset.execution_digest)) {
                    add_error(result, "package_spec.composite_asset_digest",
                              "composite asset digests must be canonical hashes", path);
                }
                if (!asset_paths.insert(asset.asset_path).second ||
                    !asset_ids.insert(asset.asset_id).second) {
                    add_error(result, "package_spec.composite_asset_duplicate",
                              "composite asset path and AssetId must be unique", path);
                }
                if (asset.asset_id == composite.root_asset_id) {
                    root_declared = asset.asset_path == composite.root_asset_path &&
                                    asset.content_digest == composite.content_digest &&
                                    asset.execution_digest == composite.execution_digest;
                }
            }
            if (!root_declared) {
                add_error(result, "package_spec.composite_root_asset",
                          "composite asset list must contain the exact root asset facts",
                          "execution.composite.assets");
            }

            std::set<std::pair<CompositePortDirection, std::string>> public_pins;
            for (std::size_t index = 0; index < composite.public_bindings.size(); ++index) {
                const auto& binding = composite.public_bindings[index];
                const auto path =
                    "execution.composite.public_bindings[" + std::to_string(index) + "]";
                if (binding.public_pin_id.empty() || contains_nul(binding.public_pin_id) ||
                    binding.direction == CompositePortDirection::kUnknown ||
                    binding.kind == CompositePortKind::kUnknown ||
                    binding.internal_asset_id.empty() || binding.internal_node_id.empty() ||
                    binding.internal_pin_id.empty()) {
                    add_error(result, "package_spec.composite_binding",
                              "composite public binding is incomplete", path);
                }
                if (binding.path && !binding.field_path.empty())
                    add_error(result, "package_spec.composite_binding_path",
                              "binding has both path and legacy field_path", path);
                if (!binding.path && !core::FieldPath::parse_legacy_dot(binding.field_path).ok())
                    add_error(result, "package_spec.composite_binding_path",
                              "binding field path is malformed", path);
                if (binding.kind == CompositePortKind::kData &&
                    (binding.schema_id.empty() || binding.type_id.empty())) {
                    add_error(result, "package_spec.composite_binding_type",
                              "composite data binding requires schema_id and type_id", path);
                }
                if (!public_pins.emplace(binding.direction, binding.public_pin_id).second) {
                    add_error(result, "package_spec.composite_binding_duplicate",
                              "composite public pin is declared more than once",
                              path + ".public_pin_id");
                }
            }

            std::set<std::pair<std::string, std::string>> dependencies;
            for (std::size_t index = 0; index < composite.dependencies.size(); ++index) {
                const auto& dependency = composite.dependencies[index];
                const auto path = "execution.composite.dependencies[" + std::to_string(index) + "]";
                if (dependency.plugin_id.empty() || dependency.version.empty() ||
                    contains_nul(dependency.plugin_id) || contains_nul(dependency.version)) {
                    add_error(result, "package_spec.dependency_identity",
                              "dependency plugin id and exact version are required", path);
                }
                if (!valid_digest(dependency.package_digest) ||
                    !valid_digest(dependency.interface_hash)) {
                    add_error(result, "package_spec.dependency_digest",
                              "dependency package and interface digests must be canonical hashes",
                              path);
                }
                if (!dependencies.emplace(dependency.plugin_id, dependency.version).second) {
                    add_error(result, "package_spec.dependency_duplicate",
                              "dependency id and version are declared more than once", path);
                }
            }
        }
    }
    if (!spec.execution.cli.wrapper_script.empty()) {
        add_error(result, "package_spec.cli_script_forbidden",
                  "arbitrary CLI wrapper scripts are forbidden", "execution.cli.wrapper_script",
                  "Use declarative argv/stdin/file mappings.");
    }
    if (spec.execution.kind == PackageExecutionKind::kGenericCli) {
        if (!spec.execution.cli.stdout_json && spec.execution.cli.output_file_field.empty()) {
            add_error(result, "package_spec.cli_output",
                      "generic CLI must declare stdout JSON or an output file", "execution.cli");
        }
        for (std::size_t i = 0; i < spec.execution.cli.argv_template.size(); ++i) {
            const auto& argument = spec.execution.cli.argv_template[i];
            if (argument.find('\0') != std::string::npos ||
                argument.find("${") != std::string::npos ||
                argument.find("$(") != std::string::npos ||
                argument.find('`') != std::string::npos) {
                add_error(result, "package_spec.cli_argv",
                          "generic CLI argv contains a forbidden script token",
                          "execution.cli.argv_template[" + std::to_string(i) + "]",
                          "Use literal argv and OpenOcean placeholders only.");
            }
        }
    }
    std::set<std::string> manifest_nodes;
    for (const auto& node : spec.plugin.spec.nodes) manifest_nodes.insert(node.id);
    std::set<std::string> declared_nodes;
    for (std::size_t i = 0; i < spec.nodes.size(); ++i) {
        const auto& node = spec.nodes[i];
        const auto path = "nodes[" + std::to_string(i) + "]";
        if (node.node_id.empty() || !manifest_nodes.contains(node.node_id)) {
            add_error(result, "package_spec.node_missing", "node role references an unknown node",
                      path + ".node_id");
        }
        if (!declared_nodes.insert(node.node_id).second) {
            add_error(result, "package_spec.node_duplicate", "node role is declared more than once",
                      path + ".node_id");
        }
        if (node.role == PluginNodeRole::kUnknown) {
            add_error(result, "package_spec.node_role", "node role is required", path + ".role");
        }
        if (node.activation_mode == PluginNodeActivationMode::kUnknown) {
            add_error(result, "package_spec.node_activation_mode",
                      "node activation mode must be exec_action or pure_data",
                      path + ".activation_mode");
        }
        if (node.activation_mode == PluginNodeActivationMode::kExecAction) {
            std::set<std::string> outcome_ids;
            bool has_success = false;
            bool has_failure = false;
            for (std::size_t outcome_index = 0; outcome_index < node.exec_outcomes.size();
                 ++outcome_index) {
                const auto& outcome = node.exec_outcomes[outcome_index];
                const auto outcome_path =
                    path + ".exec_outcomes[" + std::to_string(outcome_index) + "]";
                if (outcome.outcome_id.empty() || !outcome_ids.insert(outcome.outcome_id).second ||
                    outcome.outcome_class == blueprint::ExecOutcomeClass::kNone) {
                    add_error(result, "package_spec.exec_outcome",
                              "exec outcome requires a unique id and semantic class", outcome_path);
                }
                has_success =
                    has_success || outcome.outcome_class == blueprint::ExecOutcomeClass::kSuccess;
                has_failure = has_failure ||
                              (outcome.outcome_class == blueprint::ExecOutcomeClass::kFailure &&
                               !outcome.terminal_allowed);
                if (outcome.outcome_class == blueprint::ExecOutcomeClass::kFailure &&
                    outcome.terminal_allowed) {
                    add_error(result, "package_spec.failure_outcome_terminal",
                              "failure outcomes cannot silently terminate an activation",
                              outcome_path + ".terminal_allowed");
                }
            }
            if (!has_success || !has_failure) {
                add_error(
                    result, "package_spec.base_exec_outcomes",
                    "exec_action requires success and nonterminal failure outcomes",
                    path + ".exec_outcomes",
                    "Declare explicit success and failure classes independently of outcome IDs.");
            }
        } else if (!node.exec_outcomes.empty()) {
            add_error(result, "package_spec.pure_data_exec_outcomes",
                      "pure_data nodes cannot declare exec outcomes", path + ".exec_outcomes");
        }
        if (node.role == PluginNodeRole::kAdapter && !node.adapter.has_value()) {
            add_error(result, "package_spec.adapter_contract", "adapter role requires a contract",
                      path + ".adapter");
        }
        if (node.adapter.has_value() &&
            (node.adapter->source_schema_id.empty() || node.adapter->target_schema_id.empty())) {
            add_error(result, "package_spec.adapter_schema",
                      "adapter source and target schema ids are required", path + ".adapter",
                      "Declare both sides of the adapter contract explicitly.");
        }
        if (node.role != PluginNodeRole::kAdapter && node.adapter.has_value()) {
            add_error(result, "package_spec.adapter_role",
                      "only adapter nodes may declare adapter contracts", path + ".adapter");
        }
    }
    if (spec.plugin.certification_fault_fixture.has_value()) {
        result.merge(
            validate_certification_fault_fixture(*spec.plugin.certification_fault_fixture));
    }
    if (declared_nodes.size() != manifest_nodes.size()) {
        add_error(result, "package_spec.node_roles_incomplete",
                  "every manifest node must declare exactly one package role", "nodes");
    }
    return result;
}

nlohmann::ordered_json plugin_package_spec_to_json(const PluginPackageSpec& spec) {
    OrderedJson json{
        {"format", spec.format},
        {"plugin", editor_spec_json(spec.plugin.spec)},
        {"license", spec.plugin.license_text},
        {"nodes", OrderedJson::array()},
        {"execution",
         OrderedJson{
             {"kind", owned(to_string(spec.execution.kind))},
             {"entrypoint", spec.execution.entrypoint},
             {"source_executable", io::path_to_utf8(spec.execution.source_executable)},
             {"timeout_ms", spec.execution.timeout_ms},
             {"max_stdout_bytes", spec.execution.max_stdout_bytes},
             {"max_stderr_bytes", spec.execution.max_stderr_bytes},
             {"cli", OrderedJson{{"argv_template", spec.execution.cli.argv_template},
                                 {"stdin_json", spec.execution.cli.stdin_json},
                                 {"stdout_json", spec.execution.cli.stdout_json},
                                 {"input_artifact_field", spec.execution.cli.input_artifact_field},
                                 {"output_file_field", spec.execution.cli.output_file_field}}}}}};
    if (spec.format == kPluginPackageSpecV3Format)
        json["required_capabilities"] =
            OrderedJson::array({"domain_contracts.v1", "structured_values.v1"});
    json["execution"]["runtime_files"] = OrderedJson::array();
    for (const auto& file : spec.execution.runtime_files) {
        json["execution"]["runtime_files"].push_back(
            OrderedJson{{"source_path", io::path_to_utf8(file.source_path)},
                        {"relative_path", file.relative_path},
                        {"digest", file.digest}});
    }
    for (const auto& node : spec.nodes) {
        OrderedJson item{{"node_id", node.node_id},
                         {"role", owned(to_string(node.role))},
                         {"activation_mode", owned(to_string(node.activation_mode))},
                         {"exec_outcomes", OrderedJson::array()}};
        for (const auto& outcome : node.exec_outcomes) {
            item["exec_outcomes"].push_back(OrderedJson{
                {"outcome_id", outcome.outcome_id},
                {"display_name", outcome.display_name},
                {"outcome_class", owned(blueprint::to_string(outcome.outcome_class))},
                {"terminal_allowed", outcome.terminal_allowed},
            });
        }
        const auto& maybe_adapter = node.adapter;
        if (maybe_adapter.has_value()) {
            const auto& adapter = *maybe_adapter;
            item["adapter"] = OrderedJson{{"source_schema_id", adapter.source_schema_id},
                                          {"target_schema_id", adapter.target_schema_id},
                                          {"lossless", adapter.lossless},
                                          {"deterministic", adapter.deterministic},
                                          {"stateful", adapter.stateful},
                                          {"streaming", adapter.streaming}};
        }
        json["nodes"].push_back(std::move(item));
    }
    if (spec.execution.composite.has_value()) {
        json["execution"]["composite"] = composite_program_json(*spec.execution.composite);
    }
    if (spec.plugin.certification_fault_fixture.has_value()) {
        json["certification_fault_fixture"] =
            certification_fault_fixture_to_json(*spec.plugin.certification_fault_fixture);
    }
    // Old-format serialization is an explicit compatibility boundary.
    if (spec.format != kPluginPackageSpecV3Format) {
        for (auto& payload : json["plugin"]["payloads"])
            for (auto& field : payload["fields"]) {
                if (field.contains("default_value_object")) {
                    field["default_value"] = field["default_value_object"].dump();
                    field.erase("default_value_object");
                }
            }
        if (json["execution"].contains("composite"))
            for (auto& binding : json["execution"]["composite"]["public_bindings"]) {
                auto path = core::FieldPath::from_json(binding.at("path"));
                if (!path.ok()) throw std::invalid_argument(path.status().message());
                auto legacy = path.value().legacy_dot();
                if (!legacy.ok())
                    throw std::invalid_argument("composite path requires structured_values.v1");
                binding["field_path"] = std::move(legacy).value();
                binding.erase("path");
            }
    }
    return json;
}

Result<PluginPackageSpec> plugin_package_spec_from_json(std::string_view text) {
    auto parsed = io::parse_json(text);
    if (!parsed.ok()) return Result<PluginPackageSpec>::Error(parsed.status());
    return plugin_package_spec_from_json_object(OrderedJson(parsed.value()));
}
Result<PluginPackageSpec> plugin_package_spec_from_json_object(const OrderedJson& json) {
    try {
        auto status = io::validate_json(nlohmann::json(json));
        if (!status.ok()) return Result<PluginPackageSpec>::Error(status);
        if (!json.is_object()) throw std::runtime_error("package spec root is not an object");
        PluginPackageSpec spec;
        spec.format = json.value("format", "");
        const auto capabilities = json.value("required_capabilities", std::vector<std::string>{});
        if ((spec.format == kPluginPackageSpecV3Format &&
             capabilities != std::vector<std::string>{"domain_contracts.v1"} &&
             capabilities !=
                 std::vector<std::string>{"domain_contracts.v1", "structured_values.v1"}) ||
            (spec.format != kPluginPackageSpecV3Format && !capabilities.empty()))
            throw std::invalid_argument("unsupported or missing required contract capabilities");
        const bool structured = std::find(capabilities.begin(), capabilities.end(),
                                          "structured_values.v1") != capabilities.end();
        if (!structured) {
            for (const auto& payload : json.at("plugin").at("payloads"))
                for (const auto& field : payload.at("fields"))
                    if (field.contains("default_value_object"))
                        throw std::invalid_argument("default object requires structured_values.v1");
            if (json.at("execution").contains("composite"))
                for (const auto& binding :
                     json.at("execution").at("composite").at("public_bindings"))
                    if (binding.contains("path"))
                        throw std::invalid_argument(
                            "composite segment path requires structured_values.v1");
        }
        spec.plugin.spec = editor_spec_from_json(json.at("plugin"));
        const auto& execution = json.at("execution");
        spec.execution.kind = package_execution_kind_from_string(execution.value("kind", ""));
        spec.execution.entrypoint = execution.value("entrypoint", "");
        spec.execution.source_executable =
            io::path_from_utf8(execution.value("source_executable", std::string{}));
        for (const auto& file : execution.value("runtime_files", OrderedJson::array())) {
            spec.execution.runtime_files.push_back(PackageRuntimeFile{
                io::path_from_utf8(file.value("source_path", "")),
                file.at("relative_path").get<std::string>(), file.at("digest").get<std::string>()});
        }
        spec.execution.timeout_ms = execution.value("timeout_ms", std::uint64_t{30000});
        spec.execution.max_stdout_bytes =
            execution.value("max_stdout_bytes", std::size_t{1024ULL * 1024U});
        spec.execution.max_stderr_bytes =
            execution.value("max_stderr_bytes", std::size_t{256ULL * 1024U});
        const auto cli = execution.value("cli", OrderedJson::object());
        spec.execution.cli.argv_template = cli.value("argv_template", std::vector<std::string>{});
        spec.execution.cli.stdin_json = cli.value("stdin_json", false);
        spec.execution.cli.stdout_json = cli.value("stdout_json", false);
        spec.execution.cli.input_artifact_field = cli.value("input_artifact_field", "");
        spec.execution.cli.output_file_field = cli.value("output_file_field", "");
        spec.execution.cli.wrapper_script = cli.value("wrapper_script", "");
        if (execution.contains("composite") && execution["composite"].is_object()) {
            spec.execution.composite = composite_program_from_json(execution["composite"]);
        }
        const auto sdk_kind = spec.execution.kind == PackageExecutionKind::kPythonWorker
                                  ? SdkExecutorKind::kPythonPydantic
                              : spec.execution.kind == PackageExecutionKind::kNativeWorker
                                  ? SdkExecutorKind::kProcessWorker
                              : spec.execution.kind == PackageExecutionKind::kGenericCli
                                  ? SdkExecutorKind::kCommandExecutable
                                  : SdkExecutorKind::kInProcessCpp;
        spec.plugin =
            build_sdk_package_from_spec(spec.plugin.spec, sdk_kind, spec.execution.entrypoint,
                                        spec.execution.kind == PackageExecutionKind::kNativeWorker);
        spec.plugin.license_text = json.value("license", "");
        if (json.contains("certification_fault_fixture")) {
            auto fixture = certification_fault_fixture_from_json_object(
                json.at("certification_fault_fixture"));
            if (fixture.is_error()) {
                return Result<PluginPackageSpec>::Error(fixture.status());
            }
            spec.plugin.certification_fault_fixture = std::move(fixture).value();
        }
        for (const auto& item : json.value("nodes", OrderedJson::array())) {
            PackageNodeContract node;
            node.node_id = item.value("node_id", "");
            node.role = plugin_node_role_from_string(item.value("role", ""));
            node.activation_mode = plugin_node_activation_mode_from_string(
                item.value("activation_mode", "exec_action"));
            node.exec_outcomes.clear();
            if (item.contains("exec_outcomes") && item["exec_outcomes"].is_array()) {
                for (const auto& outcome : item["exec_outcomes"]) {
                    node.exec_outcomes.push_back(PluginExecOutcomeContract{
                        outcome.value("outcome_id", ""),
                        outcome.value("display_name", ""),
                        blueprint::exec_outcome_class_from_string(
                            outcome.value("outcome_class", "none")),
                        outcome.value("terminal_allowed", false),
                    });
                }
            }
            if (item.contains("adapter")) {
                const auto& adapter = item["adapter"];
                node.adapter = AdapterContract{
                    adapter.value("source_schema_id", ""), adapter.value("target_schema_id", ""),
                    adapter.value("lossless", false),      adapter.value("deterministic", true),
                    adapter.value("stateful", false),      adapter.value("streaming", false)};
            }
            spec.nodes.push_back(std::move(node));
        }
        const auto validation = validate_plugin_package_spec(spec);
        if (!validation.ok()) {
            return Result<PluginPackageSpec>::Error(validation_status(
                validation, "plugin package spec validation failed", "package_spec"));
        }
        return Result<PluginPackageSpec>::Ok(std::move(spec));
    } catch (const std::exception& error) {
        return Result<PluginPackageSpec>::Error(sdk_status(
            ErrorCode::kJsonSyntax, std::string("invalid plugin package spec: ") + error.what(),
            "package_spec", "Regenerate the canonical package spec."));
    }
}

}  // namespace openocean::plugin
