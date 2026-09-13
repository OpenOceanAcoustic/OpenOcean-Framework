#pragma once

#include <charconv>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace openocean::core::detail {
// Shared by Value and ParameterSet: no duplicate members, unbounded nesting, or
// integer lexemes silently rounded by the JSON library's float fallback.
inline nlohmann::json parse_value_json(std::string_view input) {
    std::vector<std::unordered_set<std::string>> members;
    auto parsed = nlohmann::json::parse(
        input, [&members](int depth, nlohmann::json::parse_event_t event, nlohmann::json& value) {
            if (depth > 64) throw std::invalid_argument("JSON nesting exceeds 64 levels");
            using Event = nlohmann::json::parse_event_t;
            if (event == Event::object_start) members.emplace_back();
            if (event == Event::key && !members.back().insert(value.get<std::string>()).second)
                throw std::invalid_argument("Duplicate JSON member");
            if (event == Event::object_end) members.pop_back();
            return true;
        });
    for (std::size_t i = 0; i < input.size();) {
        if (input[i] == '"') {
            ++i;
            while (i < input.size() && input[i] != '"') {
                if (input[i] == '\\') ++i;
                ++i;
            }
            ++i;
        } else if (input[i] == '-' || (input[i] >= '0' && input[i] <= '9')) {
            const auto end = input.find_first_not_of("0123456789+-.eE", i);
            const auto token = input.substr(i, end == std::string_view::npos ? end : end - i);
            if (token.find_first_of(".eE") == std::string_view::npos) {
                std::int64_t integer = 0;
                const auto result =
                    std::from_chars(token.data(), token.data() + token.size(), integer);
                if (result.ec != std::errc{} || result.ptr != token.data() + token.size())
                    throw std::invalid_argument("JSON integer is outside int64 range");
            } else {
                double number = 0;
                const auto result =
                    std::from_chars(token.data(), token.data() + token.size(), number);
                if (result.ec != std::errc{} || result.ptr != token.data() + token.size())
                    throw std::invalid_argument("JSON number is outside float64 range");
            }
            i += token.size();
        } else {
            ++i;
        }
    }
    return parsed;
}
}  // namespace openocean::core::detail
