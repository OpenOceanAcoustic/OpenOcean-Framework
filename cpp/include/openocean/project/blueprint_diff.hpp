#pragma once
/// @file blueprint_diff.hpp
/// @brief Stable semantic differences between Blueprint authoring documents.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/base/result.hpp"
#include "openocean/blueprint/document.hpp"
#include "openocean/project/models.hpp"

namespace openocean::project {

enum class BlueprintDiffKind : std::uint8_t {
    kAdded = 0,
    kRemoved,
    kModified,
};

struct BlueprintDiffEntry {
    BlueprintDiffKind kind = BlueprintDiffKind::kModified;
    std::string object_kind;
    std::string object_id;
    std::string field_path;
    std::string before_digest;
    std::string after_digest;

    [[nodiscard]] bool operator==(const BlueprintDiffEntry&) const noexcept = default;
};

struct BlueprintDiff {
    std::vector<BlueprintDiffEntry> entries;
};

[[nodiscard]] Result<BlueprintDiff> diff_blueprints(const blueprint::BlueprintDocument& before,
                                                    const blueprint::BlueprintDocument& after);

[[nodiscard]] Result<BlueprintDiff> diff_blueprint_assets(const BlueprintAsset& before,
                                                          std::string_view before_path,
                                                          const BlueprintAsset& after,
                                                          std::string_view after_path);

}  // namespace openocean::project
