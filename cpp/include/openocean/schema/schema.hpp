#pragma once
/// @file schema.hpp
/// @brief Schema object for data and node parameter contracts.

#include "field.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openocean {
namespace schema {

struct Schema {
    std::string name;
    std::uint32_t version = 1;
    std::string description;
    std::vector<Field> fields;

    [[nodiscard]] const Field* find_field(std::string_view field_name) const noexcept;
    [[nodiscard]] bool operator==(const Schema& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const Schema& rhs) const noexcept { return !(*this == rhs); }

    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] static Schema from_json(std::string_view json_text) noexcept;
};

void to_json(nlohmann::json& j, const Schema& schema);
void from_json(const nlohmann::json& j, Schema& schema);

}  // namespace schema
}  // namespace openocean
