#pragma once
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/base/result.hpp"
namespace openocean::contracts {
// Bounded JSON parser rejects duplicate keys before any contract validation.
[[nodiscard]] Result<nlohmann::json> parse_contract_json(std::string_view bytes);

struct ContractPackageLock {
    std::string package_id;
    std::string version;
    std::string digest;
    [[nodiscard]] bool operator==(const ContractPackageLock&) const = default;
};
// Immutable validated closure; independent of package installation and Runtime.
class DomainContractRegistry {
public:
    [[nodiscard]] static Result<DomainContractRegistry> from_descriptors(
        const std::vector<std::string>& descriptors);
    [[nodiscard]] const std::vector<ContractPackageLock>& lock() const noexcept { return lock_; }
    [[nodiscard]] Status validate_value(std::string_view id, std::string_view version,
                                        const nlohmann::json& value) const;
    [[nodiscard]] bool contains(std::string_view id, std::string_view version) const;

private:
    std::vector<ContractPackageLock> lock_;
    std::map<std::string, nlohmann::json> contracts_;
};
}  // namespace openocean::contracts
