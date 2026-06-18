#include "openocean/plugin/manifest.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <unordered_set>

namespace openocean {
namespace plugin {

namespace {

core::DomainRole domain_role_from_string(std::string_view text) noexcept {
    auto& reg = core::BuiltinRegistry::domain_roles();
    if (auto* entry = reg.find(text)) return static_cast<core::DomainRole>(entry->id);
    return core::DomainRole::kCustom;
}

core::Capability parse_capability_array(const nlohmann::json& j,
                                        std::vector<std::string>& unknowns) noexcept {
    auto capabilities = core::Capability::kNone;
    if (!j.is_array()) return capabilities;
    for (const auto& item : j) {
        if (!item.is_string()) continue;
        auto raw = item.get<std::string>();
        auto capability = capability_from_string(raw);
        if (capability == core::Capability::kNone) {
            unknowns.push_back(std::move(raw));
        } else {
            capabilities |= capability;
        }
    }
    return capabilities;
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
        if (item.is_string()) values.push_back(item.get<std::string>());
    }
    return values;
}

}  // namespace

bool RuntimeRequirement::operator==(const RuntimeRequirement& rhs) const noexcept {
    return name == rhs.name && version_constraint == rhs.version_constraint;
}

const NodeManifest* PluginManifest::find_node(std::string_view node_id) const noexcept {
    auto it = std::find_if(nodes.begin(), nodes.end(), [&](const NodeManifest& node) {
        return node.id == node_id;
    });
    return it == nodes.end() ? nullptr : &(*it);
}

bool PluginManifest::operator==(const PluginManifest& rhs) const noexcept {
    return plugin_id == rhs.plugin_id &&
           name == rhs.name &&
           version == rhs.version &&
           abi_version == rhs.abi_version &&
           runtime_requirements == rhs.runtime_requirements &&
           nodes == rhs.nodes;
}

std::string PluginManifest::to_json() const {
    nlohmann::json j;
    j["plugin_id"] = plugin_id;
    j["name"] = name;
    j["version"] = version;
    j["abi_version"] = abi_version;
    j["runtime_requirements"] = nlohmann::json::array();
    for (const auto& requirement : runtime_requirements) {
        j["runtime_requirements"].push_back({
            {"name", requirement.name},
            {"version_constraint", requirement.version_constraint},
        });
    }

    j["nodes"] = nlohmann::json::array();
    for (const auto& node : nodes) {
        nlohmann::json node_json;
        node_json["id"] = node.id;
        node_json["display_name"] = node.display_name;
        node_json["domain_role"] = std::string(to_string(node.domain_role));
        node_json["parameter_schemas"] = node.parameter_schemas;
        node_json["input_schemas"] = node.input_schemas;
        node_json["output_schemas"] = node.output_schemas;
        node_json["provided_capabilities"] = capability_names(node.provided_capabilities);
        node_json["required_capabilities"] = capability_names(node.required_capabilities);
        node_json["input_modes"] = modes_to_json(node.input_modes);
        node_json["streaming_modes"] = streaming_modes_to_json(node.streaming_modes);

        if (!node.physical_assumption.empty()) {
            nlohmann::json physical;
            physical["dimension"] = node.physical_assumption.dimension;
            physical["domain"] = node.physical_assumption.domain;
            physical["coherence"] = node.physical_assumption.coherence;
            physical["geometry"] = node.physical_assumption.geometry;
            physical["boundary_model"] = node.physical_assumption.boundary_model;
            physical["min_frequency_hz"] = node.physical_assumption.min_frequency_hz;
            physical["max_frequency_hz"] = node.physical_assumption.max_frequency_hz;
            physical["max_range_m"] = node.physical_assumption.max_range_m;
            node_json["physical_assumption"] = std::move(physical);
        }
        j["nodes"].push_back(std::move(node_json));
    }

    return j.dump();
}

PluginManifest PluginManifest::from_json(std::string_view json_text) noexcept {
    PluginManifest manifest;
    auto j = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return manifest;

    manifest.plugin_id = j.value("plugin_id", "");
    manifest.name = j.value("name", "");
    manifest.version = j.value("version", "");
    manifest.abi_version = j.value("abi_version", "");

    if (auto it = j.find("runtime_requirements"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            if (!item.is_object()) continue;
            RuntimeRequirement requirement;
            requirement.name = item.value("name", "");
            requirement.version_constraint = item.value("version_constraint", "");
            manifest.runtime_requirements.push_back(std::move(requirement));
        }
    }

    if (auto it = j.find("nodes"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            if (!item.is_object()) continue;
            NodeManifest node;
            node.id = item.value("id", "");
            node.display_name = item.value("display_name", "");
            node.domain_role = domain_role_from_string(item.value("domain_role", ""));
            if (auto param_it = item.find("parameter_schemas"); param_it != item.end()) {
                node.parameter_schemas = string_array(*param_it);
            }
            if (auto input_it = item.find("input_schemas"); input_it != item.end()) {
                node.input_schemas = string_array(*input_it);
            }
            if (auto output_it = item.find("output_schemas"); output_it != item.end()) {
                node.output_schemas = string_array(*output_it);
            }
            if (auto cap_it = item.find("provided_capabilities"); cap_it != item.end()) {
                node.provided_capabilities = parse_capability_array(*cap_it, node.unknown_capabilities);
            }
            if (auto req_it = item.find("required_capabilities"); req_it != item.end()) {
                node.required_capabilities = parse_capability_array(*req_it, node.unknown_capabilities);
            }
            if (auto modes_it = item.find("input_modes"); modes_it != item.end() && modes_it->is_array()) {
                for (const auto& mode : *modes_it) {
                    if (mode.is_string()) node.input_modes.push_back(input_mode_from_string(mode.get<std::string>()));
                }
            }
            if (auto modes_it = item.find("streaming_modes"); modes_it != item.end() && modes_it->is_array()) {
                for (const auto& mode : *modes_it) {
                    if (mode.is_string()) {
                        node.streaming_modes.push_back(streaming_mode_from_string(mode.get<std::string>()));
                    }
                }
            }
            if (auto physical_it = item.find("physical_assumption");
                physical_it != item.end() && physical_it->is_object()) {
                node.physical_assumption.dimension = physical_it->value("dimension", "");
                node.physical_assumption.domain = physical_it->value("domain", "");
                node.physical_assumption.coherence = physical_it->value("coherence", "");
                node.physical_assumption.geometry = physical_it->value("geometry", "");
                node.physical_assumption.boundary_model = physical_it->value("boundary_model", "");
                node.physical_assumption.min_frequency_hz = physical_it->value("min_frequency_hz", 0.0);
                node.physical_assumption.max_frequency_hz = physical_it->value("max_frequency_hz", 0.0);
                node.physical_assumption.max_range_m = physical_it->value("max_range_m", 0.0);
            }
            manifest.nodes.push_back(std::move(node));
        }
    }

    return manifest;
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

void ManifestValidationResult::add_error(std::string code,
                                         std::string message,
                                         std::string field_path,
                                         std::string suggestion) {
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
        if (node.id.empty()) {
            result.add_error("OO-PLUGIN-NODE-001", "node id is required", base + ".id",
                             "Provide a stable node id used by Blueprint Graph.");
        } else if (!node_ids.insert(node.id).second) {
            result.add_error("OO-PLUGIN-NODE-002", "duplicate node id: " + node.id, base + ".id",
                             "Node ids must be unique inside a plugin manifest.");
        }
        if (node.domain_role == core::DomainRole::kCustom) {
            result.add_error("OO-PLUGIN-NODE-003", "node domain_role is unknown or missing",
                             base + ".domain_role",
                             "Use a built-in DomainRole such as Source, Environment, Propagation, Receiver, or Processing.");
        }
        if (node.provided_capabilities == core::Capability::kNone &&
            node.required_capabilities == core::Capability::kNone) {
            result.add_error("OO-PLUGIN-NODE-004", "node must declare at least one capability",
                             base + ".provided_capabilities",
                             "Declare what the node provides or requires for PinType and Compiler checks.");
        }
        for (const auto& unknown : node.unknown_capabilities) {
            result.add_error("OO-PLUGIN-NODE-005", "unknown capability: " + unknown,
                             base + ".capabilities",
                             "Use a capability from core::BuiltinRegistry::capabilities().");
        }
        if (node.physical_assumption.empty() &&
            (node.domain_role == core::DomainRole::kPropagation ||
             node.domain_role == core::DomainRole::kNoise ||
             node.domain_role == core::DomainRole::kReverberation)) {
            result.add_error("OO-PLUGIN-NODE-006", "physical_assumption is required for physical model nodes",
                             base + ".physical_assumption",
                             "Declare dimension, domain, coherence, geometry, and validity range.");
        }
    }
    return result;
}

ManifestValidationResult PluginManifestRegistry::register_manifest(PluginManifest manifest) {
    auto validation = validator_.validate(manifest);
    if (!validation.ok()) return validation;
    if (find_manifest(manifest.plugin_id) != nullptr) {
        validation.add_error("OO-PLUGIN-REGISTRY-001", "plugin already registered: " + manifest.plugin_id,
                             "plugin_id", "Use a unique plugin_id or clear the registry.");
        return validation;
    }
    manifests_.push_back(std::move(manifest));
    return validation;
}

const PluginManifest* PluginManifestRegistry::find_manifest(std::string_view plugin_id) const noexcept {
    auto it = std::find_if(manifests_.begin(), manifests_.end(), [&](const PluginManifest& manifest) {
        return manifest.plugin_id == plugin_id;
    });
    return it == manifests_.end() ? nullptr : &(*it);
}

const NodeManifest* PluginManifestRegistry::find_node(std::string_view node_id) const noexcept {
    for (const auto& manifest : manifests_) {
        if (const auto* node = manifest.find_node(node_id)) return node;
    }
    return nullptr;
}

}  // namespace plugin
}  // namespace openocean
