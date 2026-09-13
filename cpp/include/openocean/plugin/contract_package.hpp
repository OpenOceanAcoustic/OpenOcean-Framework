#pragma once
#include <filesystem>
#include <string>
#include <vector>

#include "openocean/contracts/domain_contract.hpp"
namespace openocean::plugin {
// One atomic catalog publication installs the complete verified descriptor closure.
// Existing identities are immutable; this API never executes package code.
[[nodiscard]] Result<std::vector<contracts::ContractPackageLock>> install_contract_packages(
    const std::filesystem::path& store_root, const std::vector<std::string>& descriptors);
[[nodiscard]] Result<std::vector<std::string>> load_contract_packages(
    const std::filesystem::path& store_root,
    const std::vector<contracts::ContractPackageLock>& exact_lock);
}  // namespace openocean::plugin
