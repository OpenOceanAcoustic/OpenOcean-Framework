#pragma once

#include "contract_validation.hpp"
#include "sonar_role.hpp"
#include "openocean/base/result.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace openocean::contracts {

struct NodePayloadContract {
    std::string node_id;
    SonarRole role = SonarRole::kUnknown;
    std::vector<SonarRole> required_upstream_roles;
    std::vector<std::string> input_schema_ids;
    std::vector<std::string> output_schema_ids;

    [[nodiscard]] ContractValidationResult validate() const;
    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] static Result<NodePayloadContract> from_json(std::string_view json_text) noexcept;

    [[nodiscard]] bool operator==(const NodePayloadContract& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const NodePayloadContract& rhs) const noexcept { return !(*this == rhs); }
};

struct RoleGraphContext {
    std::vector<SonarRole> available_upstream_roles;
};

class RoleGraphValidator {
public:
    [[nodiscard]] static ContractValidationResult validate_node_contract(
        const NodePayloadContract& contract,
        const RoleGraphContext& context);
};

}  // namespace openocean::contracts
