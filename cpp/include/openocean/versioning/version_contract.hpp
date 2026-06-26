#pragma once
/// @file version_contract.hpp
/// @brief M19 version compatibility helpers.

#include "openocean/base/result.hpp"
#include "openocean/diagnostics/diagnostic.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openocean {
namespace versioning {

struct SemanticVersion {
    std::uint64_t major = 0;
    std::uint64_t minor = 0;
    std::uint64_t patch = 0;
    std::string suffix;

    [[nodiscard]] std::string to_string() const;
    [[nodiscard]] bool operator==(const SemanticVersion& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const SemanticVersion& rhs) const noexcept { return !(*this == rhs); }
    [[nodiscard]] bool operator<(const SemanticVersion& rhs) const noexcept;
};

[[nodiscard]] Result<SemanticVersion> parse_semantic_version(std::string_view text) noexcept;
[[nodiscard]] Result<int> compare_semantic_versions(std::string_view lhs,
                                                    std::string_view rhs) noexcept;

enum class CompatibilityStatus : std::uint8_t {
    kCompatible = 0,
    kRequiresMigration,
    kIncompatible,
};

[[nodiscard]] std::string_view to_string(CompatibilityStatus status) noexcept;

struct CompatibilityRequest {
    std::string plugin_id;
    std::string current_plugin_version;
    std::string required_plugin_version;
    std::string current_abi_version;
    std::string required_abi_version;
    std::string schema_id;
    std::string current_schema_version;
    std::string required_schema_version;
};

struct CompatibilityResult {
    CompatibilityStatus status = CompatibilityStatus::kCompatible;
    std::vector<diagnostics::Diagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept;
    void add_error(std::string code,
                   std::string message,
                   std::string field_path,
                   std::string suggestion = {});
    void add_warning(std::string code,
                     std::string message,
                     std::string field_path,
                     std::string suggestion = {});
};

[[nodiscard]] CompatibilityResult evaluate_compatibility(
    const CompatibilityRequest& request) noexcept;

}  // namespace versioning
}  // namespace openocean
