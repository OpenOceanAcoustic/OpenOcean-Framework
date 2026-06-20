#include "openocean/contracts/role_contract.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace openocean::contracts {

namespace {

bool contains_role(const std::vector<SonarRole>& roles, SonarRole role) {
    return std::find(roles.begin(), roles.end(), role) != roles.end();
}

std::vector<std::string> roles_to_strings(const std::vector<SonarRole>& roles) {
    std::vector<std::string> values;
    values.reserve(roles.size());
    for (const auto role : roles) values.push_back(std::string(to_string(role)));
    return values;
}

std::vector<SonarRole> roles_from_json(const nlohmann::json& json) {
    std::vector<SonarRole> roles;
    if (!json.is_array()) return roles;
    for (const auto& item : json) {
        if (item.is_string()) roles.push_back(sonar_role_from_string(item.get<std::string>()));
    }
    return roles;
}

}  // namespace

ContractValidationResult NodePayloadContract::validate() const {
    ContractValidationResult result;
    if (node_id.empty()) {
        result.add_error("OO-CONTRACT-ROLE-001",
                         "node contract requires node_id",
                         "node_id",
                         "Declare a stable node id.");
    }
    if (role == SonarRole::kUnknown) {
        result.add_error("OO-CONTRACT-ROLE-002",
                         "node contract requires sonar role",
                         "role",
                         "Declare a sonar equation role.");
    }
    for (const auto& schema_id : input_schema_ids) {
        if (schema_id.empty()) {
            result.add_error("OO-CONTRACT-ROLE-005",
                             "node input schema id cannot be empty",
                             "input_schema_ids",
                             "Declare schema ids for node inputs.");
        }
    }
    for (const auto& schema_id : output_schema_ids) {
        if (schema_id.empty()) {
            result.add_error("OO-CONTRACT-ROLE-004",
                             "node output schema id cannot be empty",
                             "output_schema_ids",
                             "Declare schema ids for node outputs.");
        }
    }
    return result;
}

std::string NodePayloadContract::to_json() const {
    nlohmann::json j;
    j["node_id"] = node_id;
    j["role"] = std::string(to_string(role));
    j["required_upstream_roles"] = roles_to_strings(required_upstream_roles);
    j["input_schema_ids"] = input_schema_ids;
    j["output_schema_ids"] = output_schema_ids;
    return j.dump();
}

Result<NodePayloadContract> NodePayloadContract::from_json(std::string_view json_text) noexcept {
    auto j = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        return Result<NodePayloadContract>::Error(ErrorCode::kParseError,
                                                  "node contract json is invalid");
    }
    NodePayloadContract contract;
    contract.node_id = j.value("node_id", "");
    contract.role = sonar_role_from_string(j.value("role", ""));
    if (auto it = j.find("required_upstream_roles"); it != j.end()) {
        contract.required_upstream_roles = roles_from_json(*it);
    }
    if (auto it = j.find("input_schema_ids"); it != j.end() && it->is_array()) {
        contract.input_schema_ids = it->get<std::vector<std::string>>();
    }
    if (auto it = j.find("output_schema_ids"); it != j.end() && it->is_array()) {
        contract.output_schema_ids = it->get<std::vector<std::string>>();
    }
    return Result<NodePayloadContract>::Ok(std::move(contract));
}

bool NodePayloadContract::operator==(const NodePayloadContract& rhs) const noexcept {
    return node_id == rhs.node_id
        && role == rhs.role
        && required_upstream_roles == rhs.required_upstream_roles
        && input_schema_ids == rhs.input_schema_ids
        && output_schema_ids == rhs.output_schema_ids;
}

ContractValidationResult RoleGraphValidator::validate_node_contract(
    const NodePayloadContract& contract,
    const RoleGraphContext& context) {
    auto result = contract.validate();
    for (const auto required_role : contract.required_upstream_roles) {
        if (!contains_role(context.available_upstream_roles, required_role)) {
            result.add_error("OO-CONTRACT-ROLE-003",
                             "required upstream sonar role is missing",
                             "required_upstream_roles." + std::string(to_string(required_role)),
                             "Connect a node that declares the missing upstream role.");
        }
    }
    return result;
}

}  // namespace openocean::contracts
