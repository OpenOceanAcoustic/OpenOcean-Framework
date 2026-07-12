#pragma once
/// @file edge.hpp
/// @brief Blueprint edge contract for data and execution flow.

#include "openocean/contracts/field_binding.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openocean {
namespace blueprint {

enum class EdgeKind : std::uint8_t {
    kData = 0,
    kExec,
    kEvent,
};

[[nodiscard]] std::string_view to_string(EdgeKind kind) noexcept;
[[nodiscard]] EdgeKind edge_kind_from_string(std::string_view text) noexcept;

struct Edge {
    std::string id;
    std::string from_node_id;
    std::string from_pin_id;
    std::string to_node_id;
    std::string to_pin_id;
    EdgeKind kind = EdgeKind::kData;
    std::vector<contracts::FieldBinding> field_bindings;

    [[nodiscard]] bool operator==(const Edge& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const Edge& rhs) const noexcept { return !(*this == rhs); }
};

void to_json(nlohmann::json& j, const Edge& edge);
void from_json(const nlohmann::json& j, Edge& edge);

}  // namespace blueprint
}  // namespace openocean
