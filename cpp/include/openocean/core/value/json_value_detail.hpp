#pragma once
#include "openocean/io/json.hpp"
namespace openocean::core::detail {
inline nlohmann::json parse_value_json(std::string_view input) {
    io::JsonParseOptions options;
    options.numeric_policy = io::JsonNumericPolicy::kSignedOnly;
    return io::parse_json_or_throw(input, options);
}
}  // namespace openocean::core::detail
