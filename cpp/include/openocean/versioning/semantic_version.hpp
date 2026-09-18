#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/base/result.hpp"

namespace openocean::versioning {
struct SemanticVersionValue {
    std::uint64_t major = 0;
    std::uint64_t minor = 0;
    std::uint64_t patch = 0;
    std::vector<std::string> prerelease;
    std::string identity;
};
[[nodiscard]] Result<SemanticVersionValue> parse_semantic_version_value(std::string_view version);
[[nodiscard]] int compare_semantic_version_values(const SemanticVersionValue& lhs,
                                                  const SemanticVersionValue& rhs);
enum class VersionComparison { kEqual, kLess, kLessEqual, kGreater, kGreaterEqual };
struct VersionComparator {
    VersionComparison operation = VersionComparison::kEqual;
    SemanticVersionValue version;
};
struct VersionRequirement {
    std::vector<VersionComparator> comparators;
    // Plain or '=' exact versions select an exact immutable package identity.
    std::string exact_identity;
    std::vector<SemanticVersionValue> prerelease_admissions;
    [[nodiscard]] bool matches(const SemanticVersionValue& candidate) const;
};
[[nodiscard]] Result<VersionRequirement> parse_version_requirement(std::string_view constraint);
}  // namespace openocean::versioning
