#pragma once
#include <filesystem>
#include <string>
#include <vector>

#include "openocean/contracts/domain_contract.hpp"
namespace openocean::plugin {
struct ContractPackageRequirement {
    std::string package_id;
    std::string version_constraint;
};
struct ResolvedContractPackages {
    std::vector<std::string> descriptors;
    std::vector<contracts::ContractPackageLock> lock;
};
// Resolves authoring requirements once against one immutable catalog snapshot.
// Existing exact locks must use load_contract_packages, never this resolver.
[[nodiscard]] Result<ResolvedContractPackages> resolve_contract_packages(
    const std::filesystem::path& store_root,
    const std::vector<ContractPackageRequirement>& requirements);

// One atomic catalog publication installs the complete verified descriptor closure.
// Existing identities are immutable; this API never executes package code.
[[nodiscard]] Result<std::vector<contracts::ContractPackageLock>> install_contract_packages(
    const std::filesystem::path& store_root, const std::vector<std::string>& descriptors);
[[nodiscard]] Result<std::vector<std::string>> load_contract_packages(
    const std::filesystem::path& store_root,
    const std::vector<contracts::ContractPackageLock>& exact_lock);
}  // namespace openocean::plugin
