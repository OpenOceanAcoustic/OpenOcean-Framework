#pragma once

#include "openocean/plugin/sdk.hpp"

namespace openocean::plugin::sdk_detail {
using OrderedJson = nlohmann::ordered_json;

[[nodiscard]] bool valid_digest(std::string_view value) noexcept;

[[nodiscard]] std::optional<std::string> runtime_path_key(std::string_view value);

[[nodiscard]] OrderedJson dependency_json(const PluginDependencySpec& dependency);

}  // namespace openocean::plugin::sdk_detail
