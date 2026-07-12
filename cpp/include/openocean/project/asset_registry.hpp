#pragma once

#include "openocean/project/models.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace openocean::project {

struct AssetRegistryEntry {
    AssetId asset_id;
    std::string relative_path;
    std::string asset_type = "blueprint";
    std::string document_digest;
    std::uint64_t revision = 0;
    std::vector<AssetId> dependencies;
    bool deleted = false;

    [[nodiscard]] Status validate() const;
};

class AssetRegistry {
public:
    [[nodiscard]] Status insert(AssetRegistryEntry entry);
    [[nodiscard]] Status upsert(AssetRegistryEntry entry);
    [[nodiscard]] Status validate() const;

    [[nodiscard]] const AssetRegistryEntry* find(const AssetId& asset_id) const noexcept;
    [[nodiscard]] std::vector<AssetId> dependencies_of(const AssetId& asset_id) const;
    [[nodiscard]] std::vector<AssetId> dependents_of(const AssetId& asset_id) const;
    [[nodiscard]] const std::map<AssetId, AssetRegistryEntry>& entries() const noexcept {
        return entries_;
    }

    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] static Result<AssetRegistry> from_json(std::string_view text);

private:
    std::map<AssetId, AssetRegistryEntry> entries_;
};

}  // namespace openocean::project
