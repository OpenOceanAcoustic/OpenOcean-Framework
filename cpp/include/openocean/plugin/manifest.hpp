#pragma once
#include "openocean/base/result.hpp"
/// @file manifest.hpp
/// @brief Plugin manifest contract and validation for M02.

#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "node_manifest.hpp"
#include "openocean/diagnostics/diagnostic.hpp"

namespace openocean {
namespace plugin {

struct RuntimeRequirement {
    std::string name;
    std::string version_constraint;

    [[nodiscard]] bool operator==(const RuntimeRequirement& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const RuntimeRequirement& rhs) const noexcept {
        return !(*this == rhs);
    }
};

void to_json(nlohmann::json& j, const RuntimeRequirement& requirement);
void from_json(const nlohmann::json& j, RuntimeRequirement& requirement);

struct PluginManifest {
    std::string plugin_id;
    std::string name;
    std::string version;
    std::string abi_version;
    std::vector<RuntimeRequirement> runtime_requirements;
    std::vector<NodeManifest> nodes;

    [[nodiscard]] const NodeManifest* find_node(std::string_view node_id) const noexcept;
    [[nodiscard]] bool operator==(const PluginManifest& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const PluginManifest& rhs) const noexcept {
        return !(*this == rhs);
    }

    [[nodiscard]] nlohmann::json to_json_object() const;
    [[nodiscard]] static Result<PluginManifest> from_json_object(const nlohmann::json& value);
    [[nodiscard]] static Result<PluginManifest> parse_json(std::string_view text);
    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] static PluginManifest from_json(std::string_view json_text);
    [[nodiscard]] std::string to_yaml() const;
    [[nodiscard]] static PluginManifest from_yaml(std::string_view yaml_text);
};

void to_json(nlohmann::json& j, const PluginManifest& manifest);
void from_json(const nlohmann::json& j, PluginManifest& manifest);

struct ManifestValidationResult {
    std::vector<diagnostics::Diagnostic> diagnostics;
    [[nodiscard]] bool ok() const noexcept;
    void add_error(std::string code, std::string message, std::string field_path,
                   std::string suggestion = {});
};

class PluginManifestValidator {
public:
    [[nodiscard]] ManifestValidationResult validate(const PluginManifest& manifest) const;
};

class PluginManifestRegistry {
public:
    [[nodiscard]] ManifestValidationResult register_manifest(PluginManifest manifest);
    [[nodiscard]] const PluginManifest* find_manifest(std::string_view plugin_id) const noexcept;
    [[nodiscard]] const PluginManifest* find_manifest(std::string_view plugin_id,
                                                      std::string_view version) const noexcept;
    [[nodiscard]] const PluginManifest* find_latest_manifest(
        std::string_view plugin_id) const noexcept;
    [[nodiscard]] const NodeManifest* find_node(std::string_view node_id) const noexcept;
    [[nodiscard]] const NodeManifest* find_node(std::string_view plugin_id,
                                                std::string_view version,
                                                std::string_view node_id) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return manifests_.size(); }
    void clear() noexcept { manifests_.clear(); }

private:
    std::vector<PluginManifest> manifests_;
    PluginManifestValidator validator_;
};

}  // namespace plugin
}  // namespace openocean
