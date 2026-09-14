#pragma once
#include <cstddef>
#include <nlohmann/json.hpp>
#include <string_view>

#include "openocean/base/result.hpp"
namespace openocean::io {
enum class JsonNumericPolicy { kSignedOnly, kSignedAndUnsigned };
struct JsonParseOptions {
    std::size_t max_bytes = 16U * 1024U * 1024U;
    std::size_t max_depth = 64;
    std::size_t max_nodes = 1024U * 1024U;
    JsonNumericPolicy numeric_policy = JsonNumericPolicy::kSignedAndUnsigned;
};
[[nodiscard]] Result<nlohmann::json> parse_json(std::string_view bytes,
                                                JsonParseOptions options = {});
[[nodiscard]] nlohmann::json parse_json_or_throw(std::string_view bytes,
                                                 JsonParseOptions options = {});
// Validates an already materialized object without a text serialization round trip.
[[nodiscard]] Status validate_json(const nlohmann::json& value, JsonParseOptions options = {});
}  // namespace openocean::io
