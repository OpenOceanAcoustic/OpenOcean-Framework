#pragma once

#include "openocean/base/result.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>

namespace openocean::io {

[[nodiscard]] Result<nlohmann::json> yaml_to_json(std::string_view yaml_text) noexcept;
[[nodiscard]] Result<std::string> json_to_yaml(const nlohmann::json& json) noexcept;

}  // namespace openocean::io
