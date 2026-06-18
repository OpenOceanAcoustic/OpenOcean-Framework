#pragma once
/// @file field.hpp
/// @brief Schema field contract for M02 Schema / Plugin Manifest.

#include "openocean/core/value/value.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace openocean {
namespace schema {

enum class FieldType : std::uint8_t {
    kNull = 0,
    kBool,
    kInt64,
    kFloat64,
    kString,
    kObject,
    kArray,
};

[[nodiscard]] std::string_view to_string(FieldType type) noexcept;
[[nodiscard]] FieldType field_type_from_string(std::string_view text) noexcept;

struct Field {
    std::string name;
    FieldType type = FieldType::kNull;
    bool required = false;
    std::string unit;
    std::string description;
    core::Value default_value;

    [[nodiscard]] bool has_default() const noexcept { return !default_value.is_null(); }
    [[nodiscard]] bool operator==(const Field& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const Field& rhs) const noexcept { return !(*this == rhs); }
};

void to_json(nlohmann::json& j, const Field& field);
void from_json(const nlohmann::json& j, Field& field);

}  // namespace schema
}  // namespace openocean
