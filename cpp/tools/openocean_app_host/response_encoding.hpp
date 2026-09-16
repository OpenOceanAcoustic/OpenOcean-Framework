#pragma once
#include <cstddef>
#include <nlohmann/json.hpp>
#include <string>
namespace openocean::app_host {
// Protocol boundary: library serialization into a bounded byte buffer, never
// dump an unbounded response and only check its length afterwards.
std::string encode_response(const nlohmann::ordered_json& value, std::size_t max_bytes);
}  // namespace openocean::app_host
