#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/base/result.hpp"

namespace openocean::plugin::sdk_detail {
struct ContractSemVer {
    std::uint64_t major = 0;
    std::uint64_t minor = 0;
    std::uint64_t patch = 0;
    std::vector<std::string> prerelease;
    std::string identity;
};
[[nodiscard]] Result<ContractSemVer> parse_contract_semver(std::string_view version);
[[nodiscard]] int compare_contract_semver(const ContractSemVer& lhs, const ContractSemVer& rhs);
struct ContractVersionComparator {
    std::string operation;
    ContractSemVer version;
};
struct ContractVersionConstraint {
    std::vector<ContractVersionComparator> comparators;
    // Plain or '=' exact versions select an exact immutable package identity.
    std::string exact_identity;
    std::vector<ContractSemVer> prerelease_admissions;
    [[nodiscard]] bool matches(const ContractSemVer& candidate) const;
};
[[nodiscard]] Result<ContractVersionConstraint> parse_contract_version_constraint(
    std::string_view constraint);
}  // namespace openocean::plugin::sdk_detail
