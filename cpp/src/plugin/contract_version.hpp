#pragma once
#include "openocean/versioning/semantic_version.hpp"
namespace openocean::plugin::sdk_detail {
using ContractSemVer = versioning::SemanticVersionValue;
using ContractVersionConstraint = versioning::VersionRequirement;
inline Result<ContractSemVer> parse_contract_semver(std::string_view text) {
    return versioning::parse_semantic_version_value(text);
}
inline int compare_contract_semver(const ContractSemVer& a, const ContractSemVer& b) {
    return versioning::compare_semantic_version_values(a, b);
}
inline Result<ContractVersionConstraint> parse_contract_version_constraint(std::string_view text) {
    return versioning::parse_version_requirement(text);
}
}  // namespace openocean::plugin::sdk_detail
