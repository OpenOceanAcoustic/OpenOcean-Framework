#pragma once

#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

#include "openocean/base/result.hpp"

namespace openocean::io {

[[nodiscard]] Result<nlohmann::json> yaml_to_json(std::string_view yaml_text) noexcept;
[[nodiscard]] Result<std::string> json_to_yaml(const nlohmann::json& json) noexcept;

}  // namespace openocean::io
