#include "openocean/plugin/manifest.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <unordered_set>

#include "openocean/io/json.hpp"
#include "openocean/io/yaml.hpp"
#include "openocean/versioning/version_contract.hpp"

namespace openocean {
namespace plugin {

namespace {

std::string scalar_to_string(const nlohmann::json& value) {
    if (value.is_string()) return value.get<std::string>();
    if (value.is_number_integer() || value.is_number_unsigned() || value.is_number_float()) {
        return value.dump();
    }
    if (value.is_boolean()) return value.get<bool>() ? "true" : "false";
    return {};
}

std::string string_field(const nlohmann::json& j, const char* key) {
    if (auto it = j.find(key); it != j.end()) return scalar_to_string(*it);
    return {};
}

nlohmann::json modes_to_json(const std::vector<InputMode>& modes) {
    nlohmann::json j = nlohmann::json::array();
    for (auto mode : modes) j.push_back(std::string(to_string(mode)));
    return j;
}

nlohmann::json streaming_modes_to_json(const std::vector<StreamingMode>& modes) {
    nlohmann::json j = nlohmann::json::array();
    for (auto mode : modes) j.push_back(std::string(to_string(mode)));
    return j;
}

std::vector<std::string> string_array(const nlohmann::json& j) {
    std::vector<std::string> values;
    if (!j.is_array()) return values;
    for (const auto& item : j) {
        auto value = scalar_to_string(item);
        if (!value.empty()) values.push_back(std::move(value));
    }
    return values;
}

[[nodiscard]] bool version_less(std::string_view lhs, std::string_view rhs) noexcept {
    auto compared = versioning::compare_semantic_versions(lhs, rhs);
    if (compared.ok()) return compared.value() < 0;
    return lhs < rhs;
}

}  // namespace

bool RuntimeRequirement::operator==(const RuntimeRequirement& rhs) const noexcept {
    return name == rhs.name && version_constraint == rhs.version_constraint;
}

const NodeManifest* PluginManifest::find_node(std::string_view node_id) const noexcept {
    auto it = std::find_if(nodes.begin(), nodes.end(),
                           [&](const NodeManifest& node) { return node.id == node_id; });
    return it == nodes.end() ? nullptr : &(*it);
}

bool PluginManifest::operator==(const PluginManifest& rhs) const noexcept {
    return plugin_id == rhs.plugin_id && name == rhs.name && version == rhs.version &&
           abi_version == rhs.abi_version && runtime_requirements == rhs.runtime_requirements &&
           nodes == rhs.nodes;
}

void to_json(nlohmann::json& j, const RuntimeRequirement& requirement) {
    j = nlohmann::json{
        {"name", requirement.name},
        {"version_constraint", requirement.version_constraint},
    };
}

void from_json(const nlohmann::json& j, RuntimeRequirement& requirement) {
    if (!j.is_object()) return;
    requirement.name = string_field(j, "name");
    requirement.version_constraint = string_field(j, "version_constraint");
}

void to_json(nlohmann::json& j, const ManifestPortSpec& port) {
    j = {{"id", port.id},
         {"schema_id", port.schema_id},
         {"schema_version", port.schema_version},
         {"role", port.role}};
}

void from_json(const nlohmann::json& j, ManifestPortSpec& port) {
    port.id = j.at("id").get<std::string>();
    port.schema_id = j.at("schema_id").get<std::string>();
    port.schema_version = j.at("schema_version").get<std::string>();
    port.role = j.value("role", std::string{});
}

void to_json(nlohmann::json& j, const NodeManifest& node) {
    j = nlohmann::json{
        {"id", node.id},
        {"display_name", node.display_name},
        {"parameter_schemas", node.parameter_schemas},
        {"input_schemas", node.input_schemas},
        {"output_schemas", node.output_schemas},
        {"input_modes", modes_to_json(node.input_modes)},
        {"streaming_modes", streaming_modes_to_json(node.streaming_modes)},
    };
    if (!node.input_ports.empty()) j["input_ports"] = node.input_ports;
    if (!node.output_ports.empty()) j["output_ports"] = node.output_ports;
}

void from_json(const nlohmann::json& j, NodeManifest& node) {
    if (!j.is_object()) return;

    node.id = string_field(j, "id");
    node.display_name = string_field(j, "display_name");
    node.input_ports = j.value("input_ports", std::vector<ManifestPortSpec>{});
    node.output_ports = j.value("output_ports", std::vector<ManifestPortSpec>{});
    node.parameter_schemas.clear();
    node.input_schemas.clear();
    node.output_schemas.clear();
    node.input_modes.clear();
    node.streaming_modes.clear();

    if (auto param_it = j.find("parameter_schemas"); param_it != j.end()) {
        node.parameter_schemas = string_array(*param_it);
    }
    if (auto input_it = j.find("input_schemas"); input_it != j.end()) {
        node.input_schemas = string_array(*input_it);
    }
    if (auto output_it = j.find("output_schemas"); output_it != j.end()) {
        node.output_schemas = string_array(*output_it);
    }
    if (auto modes_it = j.find("input_modes"); modes_it != j.end() && modes_it->is_array()) {
        for (const auto& mode : *modes_it) {
            if (mode.is_string())
                node.input_modes.push_back(input_mode_from_string(mode.get<std::string>()));
        }
    }
    if (auto modes_it = j.find("streaming_modes"); modes_it != j.end() && modes_it->is_array()) {
        for (const auto& mode : *modes_it) {
            if (mode.is_string()) {
                node.streaming_modes.push_back(streaming_mode_from_string(mode.get<std::string>()));
            }
        }
    }
}

void to_json(nlohmann::json& j, const PluginManifest& manifest) {
    j = nlohmann::json{
        {"plugin_id", manifest.plugin_id},
        {"name", manifest.name},
        {"version", manifest.version},
        {"abi_version", manifest.abi_version},
        {"runtime_requirements", manifest.runtime_requirements},
        {"nodes", manifest.nodes},
    };
}

void from_json(const nlohmann::json& j, PluginManifest& manifest) {
    if (!j.is_object()) return;

    manifest.plugin_id = string_field(j, "plugin_id");
    manifest.name = string_field(j, "name");
    manifest.version = string_field(j, "version");
    manifest.abi_version = string_field(j, "abi_version");
    manifest.runtime_requirements.clear();
    manifest.nodes.clear();

    if (auto it = j.find("runtime_requirements"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            RuntimeRequirement requirement;
            from_json(item, requirement);
            manifest.runtime_requirements.push_back(std::move(requirement));
        }
    }

    if (auto it = j.find("nodes"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            NodeManifest node;
            from_json(item, node);
            manifest.nodes.push_back(std::move(node));
        }
    }
}

nlohmann::json PluginManifest::to_json_object() const { return nlohmann::json(*this); }
std::string PluginManifest::to_json() const { return to_json_object().dump(); }
Result<PluginManifest> PluginManifest::from_json_object(const nlohmann::json& value) try {
    auto status = io::validate_json(value);
    if (!status.ok()) return Result<PluginManifest>::Error(status);
    if (!value.is_object())
        return Result<PluginManifest>::Error(ErrorCode::kTypeMismatch,
                                             "manifest must be an object");
    PluginManifest manifest;
    openocean::plugin::from_json(value, manifest);
    return Result<PluginManifest>::Ok(std::move(manifest));
} catch (const std::exception& error) {
    return Result<PluginManifest>::Error(ErrorCode::kParseError, error.what());
}
Result<PluginManifest> PluginManifest::parse_json(std::string_view text) {
    auto value = io::parse_json(text);
    if (!value.ok()) return Result<PluginManifest>::Error(value.status());
    return from_json_object(value.value());
}
PluginManifest PluginManifest::from_json(std::string_view text) {
    auto value = parse_json(text);
    if (!value.ok()) throw std::invalid_argument(value.status().message());
    return std::move(value).value();
}
std::string PluginManifest::to_yaml() const {
    auto value = io::json_to_yaml(to_json_object());
    if (!value.ok()) throw std::invalid_argument(value.status().message());
    return std::move(value).value();
}
PluginManifest PluginManifest::from_yaml(std::string_view text) {
    auto value = io::yaml_to_json(text);
    if (!value.ok()) throw std::invalid_argument(value.status().message());
    auto manifest = from_json_object(value.value());
    if (!manifest.ok()) throw std::invalid_argument(manifest.status().message());
    return std::move(manifest).value();
}

bool ManifestValidationResult::ok() const noexcept {
    for (const auto& diag : diagnostics) {
        if (diag.severity == diagnostics::Severity::kError ||
            diag.severity == diagnostics::Severity::kFatal) {
            return false;
        }
    }
    return true;
}

void ManifestValidationResult::add_error(std::string code, std::string message,
                                         std::string field_path, std::string suggestion) {
    auto diag = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    diag.field_path = std::move(field_path);
    diag.suggestion = std::move(suggestion);
    diagnostics.push_back(std::move(diag));
}

ManifestValidationResult PluginManifestValidator::validate(const PluginManifest& manifest) const {
    ManifestValidationResult result;
    if (manifest.plugin_id.empty()) {
        result.add_error("OO-PLUGIN-001", "plugin_id is required", "plugin_id",
                         "Use a stable reverse-DNS or project-scoped plugin identifier.");
    }
    if (manifest.version.empty()) {
        result.add_error("OO-PLUGIN-002", "plugin version is required", "version",
                         "Declare the plugin version so cache fingerprints can include it.");
    }
    if (manifest.abi_version.empty()) {
        result.add_error("OO-PLUGIN-003", "abi_version is required", "abi_version",
                         "Declare the ABI version before registering nodes.");
    }
    if (manifest.nodes.empty()) {
        result.add_error("OO-PLUGIN-004", "manifest must declare at least one node", "nodes",
                         "Add one NodeManifest entry.");
    }

    std::unordered_set<std::string> node_ids;
    for (std::size_t i = 0; i < manifest.nodes.size(); ++i) {
        const auto& node = manifest.nodes[i];
        const auto base = "nodes[" + std::to_string(i) + "]";
        std::unordered_set<std::string> port_ids;
        auto check_ports = [&](const auto& ports, const auto& schemas) {
            for (const auto& port : ports) {
                if (port.id.empty() || !port_ids.insert(port.id).second ||
                    port.schema_version.empty() ||
                    std::find(schemas.begin(), schemas.end(), port.schema_id) == schemas.end())
                    result.add_error(
                        "OO-PLUGIN-PORT-001", "invalid contract object port",
                        base + ".ports." + port.id,
                        "Declare unique port ids and exact versions referencing exported schemas.");
            }
        };
        check_ports(node.input_ports, node.input_schemas);
        check_ports(node.output_ports, node.output_schemas);
        if (node.id.empty()) {
            result.add_error("OO-PLUGIN-NODE-001", "node id is required", base + ".id",
                             "Provide a stable node id used by Blueprint Graph.");
        } else if (!node_ids.insert(node.id).second) {
            result.add_error("OO-PLUGIN-NODE-002", "duplicate node id: " + node.id, base + ".id",
                             "Node ids must be unique inside a plugin manifest.");
        }
    }
    return result;
}

ManifestValidationResult PluginManifestRegistry::register_manifest(PluginManifest manifest) {
    auto validation = validator_.validate(manifest);
    if (!validation.ok()) return validation;
    if (find_manifest(manifest.plugin_id, manifest.version) != nullptr) {
        validation.add_error(
            "OO-PLUGIN-REGISTRY-001",
            "plugin version already registered: " + manifest.plugin_id + "@" + manifest.version,
            "plugin_id", "Register each plugin_id + version pair once, or clear the registry.");
        return validation;
    }
    manifests_.push_back(std::move(manifest));
    return validation;
}

const PluginManifest* PluginManifestRegistry::find_manifest(
    std::string_view plugin_id) const noexcept {
    return find_latest_manifest(plugin_id);
}

const PluginManifest* PluginManifestRegistry::find_manifest(
    std::string_view plugin_id, std::string_view version) const noexcept {
    auto it =
        std::find_if(manifests_.begin(), manifests_.end(), [&](const PluginManifest& manifest) {
            return manifest.plugin_id == plugin_id && manifest.version == version;
        });
    return it == manifests_.end() ? nullptr : &(*it);
}

const PluginManifest* PluginManifestRegistry::find_latest_manifest(
    std::string_view plugin_id) const noexcept {
    const PluginManifest* latest = nullptr;
    for (const auto& manifest : manifests_) {
        if (manifest.plugin_id != plugin_id) continue;
        if (latest == nullptr || version_less(latest->version, manifest.version)) {
            latest = &manifest;
        }
    }
    return latest;
}

const NodeManifest* PluginManifestRegistry::find_node(std::string_view node_id) const noexcept {
    std::vector<const PluginManifest*> manifests;
    manifests.reserve(manifests_.size());
    for (const auto& manifest : manifests_) {
        manifests.push_back(&manifest);
    }
    std::sort(manifests.begin(), manifests.end(), [](const auto* lhs, const auto* rhs) {
        if (lhs->plugin_id != rhs->plugin_id) return lhs->plugin_id < rhs->plugin_id;
        return version_less(rhs->version, lhs->version);
    });
    for (const auto* manifest : manifests) {
        if (const auto* node = manifest->find_node(node_id)) return node;
    }
    return nullptr;
}

const NodeManifest* PluginManifestRegistry::find_node(std::string_view plugin_id,
                                                      std::string_view version,
                                                      std::string_view node_id) const noexcept {
    const auto* manifest =
        version.empty() ? find_latest_manifest(plugin_id) : find_manifest(plugin_id, version);
    return manifest == nullptr ? nullptr : manifest->find_node(node_id);
}

}  // namespace plugin
}  // namespace openocean
