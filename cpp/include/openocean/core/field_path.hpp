#pragma once

#include <compare>
#include <cstddef>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "openocean/base/result.hpp"

namespace openocean::core {
struct FieldPathSegment {
    std::variant<std::string, std::size_t> value;
    [[nodiscard]] static FieldPathSegment key(std::string text) { return {std::move(text)}; }
    [[nodiscard]] static FieldPathSegment index(std::size_t number) { return {number}; }
    [[nodiscard]] bool is_key() const noexcept {
        return std::holds_alternative<std::string>(value);
    }
    [[nodiscard]] bool is_index() const noexcept { return !is_key(); }
    [[nodiscard]] const std::string& key() const { return std::get<std::string>(value); }
    [[nodiscard]] std::size_t index() const { return std::get<std::size_t>(value); }
    [[nodiscard]] auto operator<=>(const FieldPathSegment&) const = default;
};

class FieldPath {
public:
    static constexpr std::size_t kMaxDepth = 64;
    static constexpr std::size_t kMaxKeyBytes = 4096;
    [[nodiscard]] static FieldPath root() { return {}; }
    [[nodiscard]] static Result<FieldPath> from_segments(std::vector<FieldPathSegment> segments);
    [[nodiscard]] static Result<FieldPath> from_json(const nlohmann::json& segments);
    // Compatibility grammar: tokens remain object keys until schema resolution.
    [[nodiscard]] static Result<FieldPath> parse_legacy_dot(std::string_view path);
    [[nodiscard]] const std::vector<FieldPathSegment>& segments() const noexcept {
        return segments_;
    }
    [[nodiscard]] bool empty() const noexcept { return segments_.empty(); }
    [[nodiscard]] nlohmann::json to_json() const;
    [[nodiscard]] Result<std::string> legacy_dot() const;
    [[nodiscard]] Result<nlohmann::json> read(const nlohmann::json& root) const;
    // Transactional: on failure the caller's root remains unchanged.
    [[nodiscard]] Status assign(nlohmann::json& root, nlohmann::json value,
                                bool create_missing = false) const;
    [[nodiscard]] auto operator<=>(const FieldPath&) const = default;

private:
    std::vector<FieldPathSegment> segments_;
};
}  // namespace openocean::core
