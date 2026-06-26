#include "openocean/plugin/manifest.hpp"
#include "openocean/io/yaml.hpp"
#include "openocean/versioning/version_contract.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <optional>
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

std::optional<double> parse_finite_double(std::string_view text) noexcept {
    if (text.empty()) return std::nullopt;
    const std::string copy(text);
    errno = 0;
    char* end = nullptr;
    const double value = std::strtod(copy.c_str(), &end);
    if (errno == ERANGE || end == copy.c_str() || *end != '\0' || !std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

double number_field(const nlohmann::json& j, const char* key, double fallback = 0.0) {
    const auto it = j.find(key);
    if (it == j.end()) return fallback;
    if (it->is_number()) return it->get<double>();
    if (it->is_string()) {
        if (auto parsed = parse_finite_double(it->get<std::string>())) return *parsed;
    }
    return fallback;
}

[[nodiscard]] bool requires_capability_declaration(core::DomainRole role) noexcept {
    switch (role) {
        case core::DomainRole::kPropagation:
        case core::DomainRole::kNoise:
        case core::DomainRole::kReverberation:
        case core::DomainRole::kSynthesis:
        case core::DomainRole::kProcessing:
        case core::DomainRole::kDetection:
        case core::DomainRole::kInversion:
        case core::DomainRole::kVisualization:
        case core::DomainRole::kDataSink:
            return true;
        case core::DomainRole::kSource:
        case core::DomainRole::kEnvironment:
        case core::DomainRole::kReceiver:
        case core::DomainRole::kDataSource:
        case core::DomainRole::kControl:
        case core::DomainRole::kCustom:
            return false;
    }
    return false;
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

void to_json(nlohmann::json& j, const PhysicalAssumption& assumption) {
    j = nlohmann::json{
        {"dimension", assumption.dimension},
        {"domain", assumption.domain},
        {"coherence", assumption.coherence},
        {"geometry", assumption.geometry},
        {"boundary_model", assumption.boundary_model},
        {"min_frequency_hz", assumption.min_frequency_hz},
        {"max_frequency_hz", assumption.max_frequency_hz},
        {"max_range_m", assumption.max_range_m},
    };
}

void from_json(const nlohmann::json& j, PhysicalAssumption& assumption) {
    if (!j.is_object()) return;
    assumption.dimension = string_field(j, "dimension");
    assumption.domain = string_field(j, "domain");
    assumption.coherence = string_field(j, "coherence");
    assumption.geometry = string_field(j, "geometry");
    assumption.boundary_model = string_field(j, "boundary_model");
    assumption.min_frequency_hz = number_field(j, "min_frequency_hz");
    assumption.max_frequency_hz = number_field(j, "max_frequency_hz");
    assumption.max_range_m = number_field(j, "max_range_m");
}

void to_json(nlohmann::json& j, const NodeManifest& node) {
    j = nlohmann::json{
        {"id", node.id},
        {"display_name", node.display_name},
        {"domain_role", std::string(to_string(node.domain_role))},
        {"parameter_schemas", node.parameter_schemas},
        {"input_schemas", node.input_schemas},
        {"output_schemas", node.output_schemas},
        {"provided_capabilities", capability_names(node.provided_capabilities)},
        {"required_capabilities", capability_names(node.required_capabilities)},
        {"input_modes", modes_to_json(node.input_modes)},
        {"streaming_modes", streaming_modes_to_json(node.streaming_modes)},
    };
    if (!node.physical_assumption.empty()) {
        j["physical_assumption"] = node.physical_assumption;
    }
}

void from_json(const nlohmann::json& j, NodeManifest& node) {
    if (!j.is_object()) return;

    node.id = string_field(j, "id");
    node.display_name = string_field(j, "display_name");
    node.domain_role = domain_role_from_string(string_field(j, "domain_role"));
    node.parameter_schemas.clear();
    node.input_schemas.clear();
    node.output_schemas.clear();
    node.unknown_capabilities.clear();
    node.input_modes.clear();
    node.streaming_modes.clear();
    node.provided_capabilities = core::Capability::kNone;
    node.required_capabilities = core::Capability::kNone;
    node.physical_assumption = {};

    if (auto param_it = j.find("parameter_schemas"); param_it != j.end()) {
        node.parameter_schemas = string_array(*param_it);
    }
    if (auto input_it = j.find("input_schemas"); input_it != j.end()) {
        node.input_schemas = string_array(*input_it);
    }
    if (auto output_it = j.find("output_schemas"); output_it != j.end()) {
        node.output_schemas = string_array(*output_it);
    }
    if (auto cap_it = j.find("provided_capabilities"); cap_it != j.end()) {
        node.provided_capabilities = parse_capability_array(*cap_it, node.unknown_capabilities);
    }
    if (auto req_it = j.find("required_capabilities"); req_it != j.end()) {
        node.required_capabilities = parse_capability_array(*req_it, node.unknown_capabilities);
    }
    if (auto modes_it = j.find("input_modes"); modes_it != j.end() && modes_it->is_array()) {
        for (const auto& mode : *modes_it) {
            if (mode.is_string()) node.input_modes.push_back(input_mode_from_string(mode.get<std::string>()));
        }
    }
    if (auto modes_it = j.find("streaming_modes"); modes_it != j.end() && modes_it->is_array()) {
        for (const auto& mode : *modes_it) {
            if (mode.is_string()) {
                node.streaming_modes.push_back(streaming_mode_from_string(mode.get<std::string>()));
            }
        }
    }
    if (auto physical_it = j.find("physical_assumption");
        physical_it != j.end() && physical_it->is_object()) {
        from_json(*physical_it, node.physical_assumption);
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

std::string PluginManifest::to_json() const {
    nlohmann::json j = *this;
    return j.dump();
}

PluginManifest PluginManifest::from_json(std::string_view json_text) noexcept {
    PluginManifest manifest;
    auto j = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return manifest;
    openocean::plugin::from_json(j, manifest);
    return manifest;
}

std::string PluginManifest::to_yaml() const {
    nlohmann::json j = *this;
    auto yaml = io::json_to_yaml(j);
    if (yaml.is_error()) return {};
    return std::move(yaml).value();
}

PluginManifest PluginManifest::from_yaml(std::string_view yaml_text) noexcept {
    PluginManifest manifest;
    auto parsed = io::yaml_to_json(yaml_text);
    if (parsed.is_error()) return manifest;
    try {
        const auto& j = parsed.value();
        if (!j.is_object()) return manifest;
        openocean::plugin::from_json(j, manifest);
    } catch (...) {
        return PluginManifest{};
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
        if (requires_capability_declaration(node.domain_role) &&
            node.provided_capabilities == core::Capability::kNone &&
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
    if (find_manifest(manifest.plugin_id, manifest.version) != nullptr) {
        validation.add_error("OO-PLUGIN-REGISTRY-001",
                             "plugin version already registered: " + manifest.plugin_id + "@" + manifest.version,
                             "plugin_id",
                             "Register each plugin_id + version pair once, or clear the registry.");
        return validation;
    }
    manifests_.push_back(std::move(manifest));
    return validation;
}

const PluginManifest* PluginManifestRegistry::find_manifest(std::string_view plugin_id) const noexcept {
    return find_latest_manifest(plugin_id);
}

const PluginManifest* PluginManifestRegistry::find_manifest(std::string_view plugin_id,
                                                            std::string_view version) const noexcept {
    auto it = std::find_if(manifests_.begin(), manifests_.end(), [&](const PluginManifest& manifest) {
        return manifest.plugin_id == plugin_id && manifest.version == version;
    });
    return it == manifests_.end() ? nullptr : &(*it);
}

const PluginManifest* PluginManifestRegistry::find_latest_manifest(std::string_view plugin_id) const noexcept {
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
    const auto* manifest = version.empty()
        ? find_latest_manifest(plugin_id)
        : find_manifest(plugin_id, version);
    return manifest == nullptr ? nullptr : manifest->find_node(node_id);
}

}  // namespace plugin
}  // namespace openocean
