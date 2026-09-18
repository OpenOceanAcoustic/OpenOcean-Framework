#pragma once

#include "openocean/plugin/sdk.hpp"

namespace openocean::plugin::sdk_detail {

[[nodiscard]] std::string owned(std::string_view value);

[[nodiscard]] Status sdk_status(ErrorCode code, std::string message, std::string field_path,
                                std::string suggestion);

[[nodiscard]] Status validation_status(const contracts::ContractValidationResult& validation,
                                       std::string message,
                                       std::string fallback_field = "sdk.validation");

void add_error(contracts::ContractValidationResult& result, std::string code, std::string message,
               std::string field_path, std::string suggestion = {});

}  // namespace openocean::plugin::sdk_detail
