#pragma once
#include <cstddef>
#include <string>
#include <nlohmann/json.hpp>
namespace openocean::app_host {
// Protocol boundary: library serialization into a bounded byte buffer, never
// dump an unbounded response and only check its length afterwards.
std::string encode_response(const nlohmann::ordered_json& value, std::size_t max_bytes);
}
