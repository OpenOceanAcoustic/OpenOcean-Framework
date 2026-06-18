#pragma once
/// @file node.hpp
/// @brief Blueprint node contract and UI metadata.

#include "pin.hpp"

#include <nlohmann/json_fwd.hpp>

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace openocean {
namespace blueprint {

struct NodeMetadata {
    double position_x = 0.0;
    double position_y = 0.0;
    std::string comment;
    std::map<std::string, std::string> ui;

    [[nodiscard]] bool operator==(const NodeMetadata& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const NodeMetadata& rhs) const noexcept { return !(*this == rhs); }
};

struct Node {
    std::string id;
    std::string manifest_node_id;
    std::string display_name;
    std::string plugin_id;
    std::uint32_t contract_version = 1;
    std::string adapter_id;
    std::string dataset_mapping_id;
    std::string input_mode;
    std::string streaming_mode;
    std::vector<Pin> inputs;
    std::vector<Pin> outputs;
    NodeMetadata metadata;

    [[nodiscard]] const Pin* find_pin(std::string_view pin_id) const noexcept;
    [[nodiscard]] Pin* find_pin(std::string_view pin_id) noexcept;
    [[nodiscard]] bool operator==(const Node& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const Node& rhs) const noexcept { return !(*this == rhs); }
};

void to_json(nlohmann::json& j, const NodeMetadata& metadata);
void from_json(const nlohmann::json& j, NodeMetadata& metadata);
void to_json(nlohmann::json& j, const Node& node);
void from_json(const nlohmann::json& j, Node& node);

}  // namespace blueprint
}  // namespace openocean
