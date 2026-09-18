#pragma once

#include <cstdint>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/blueprint/document.hpp"
#include "openocean/project/asset_id.hpp"

namespace openocean::project {

inline constexpr std::string_view kProjectManifestFormat = "openocean.blueprint_project";
inline constexpr std::uint32_t kProjectManifestVersion = 1;
inline constexpr std::string_view kBlueprintAssetFormat = "openocean.blueprint_asset";
inline constexpr std::uint32_t kBlueprintAssetVersion = 2;

struct AssetReference {
    AssetId asset_id;
    std::optional<std::string> expected_type;
    std::optional<std::string> pinned_digest;

    [[nodiscard]] Status validate() const;
};

struct BlueprintProjectManifest {
    std::string format = std::string(kProjectManifestFormat);
    std::uint32_t format_version = kProjectManifestVersion;
    AssetId project_id;
    std::string name;
    std::string asset_root = "Assets/Blueprints";
    std::string registry_path = ".openocean/registry.json";
    std::map<std::string, nlohmann::json> settings;

    [[nodiscard]] Status validate() const;
    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] static Result<BlueprintProjectManifest> from_json(std::string_view text);
};

struct BlueprintAsset {
    std::string format = std::string(kBlueprintAssetFormat);
    std::uint32_t format_version = kBlueprintAssetVersion;
    AssetId asset_id;
    std::string asset_type = "workflow_blueprint";
    std::string display_name;
    blueprint::BlueprintDocument document;
    blueprint::BlueprintLanguageContract language;
    std::vector<AssetReference> dependencies;
    // Transient import fact used to validate a registry while a v1 document is
    // normalized to v2 in memory. It is never serialized as authoring state.
    std::string source_document_digest;

    [[nodiscard]] Status validate() const;
    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] nlohmann::json to_json_value() const;
    [[nodiscard]] static Result<BlueprintAsset> from_json_value(const nlohmann::json& value);
    [[nodiscard]] static Result<BlueprintAsset> from_json(std::string_view text);
};

}  // namespace openocean::project
