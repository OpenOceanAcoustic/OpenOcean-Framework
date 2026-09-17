#pragma once
/// @file node.hpp
/// @brief Blueprint node contract and UI metadata.

#include <cstdint>
#include <map>
#include <nlohmann/json_fwd.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "language.hpp"
#include "openocean/simulation/contracts.hpp"
#include "pin.hpp"

namespace openocean {
namespace blueprint {

enum class NodeActivationMode : std::uint8_t {
    kExecAction = 0,
    kPureData,
};

[[nodiscard]] std::string_view to_string(NodeActivationMode mode) noexcept;
[[nodiscard]] NodeActivationMode node_activation_mode_from_string(std::string_view text) noexcept;

struct NodeMetadata {
    double position_x = 0.0;
    double position_y = 0.0;
    std::string comment;
    std::map<std::string, std::string> ui;

    [[nodiscard]] bool operator==(const NodeMetadata& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const NodeMetadata& rhs) const noexcept {
        return !(*this == rhs);
    }
};

enum class ControlNodeKind : std::uint8_t {
    kNone = 0,
    kEntry,
    kIf,
    kSequence,
    kForEach,
    kWhile,
    kContinue,
    kBreak,
    kPhi,
    kReturn,
    kParallelFork,
    kParallelJoin,
    kSubWorkflow,
    kOptimizer,
    kUnknown,
};

[[nodiscard]] std::string_view to_string(ControlNodeKind kind) noexcept;
[[nodiscard]] ControlNodeKind control_node_kind_from_string(std::string_view text) noexcept;

struct ControlSpec {
    ControlNodeKind kind = ControlNodeKind::kNone;
    std::uint32_t version = 1;
    std::uint64_t max_iterations = 0;
    std::uint64_t max_elapsed_ms = 0;
    std::string subworkflow_id;
    std::string parameter_pin_id;
    std::string condition_pin_id;
    std::string body_entry_pin_id;
    std::map<std::string, std::string> attributes;

    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] bool operator==(const ControlSpec& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const ControlSpec& rhs) const noexcept { return !(*this == rhs); }
};

struct Node {
    std::string id;
    std::string manifest_node_id;
    std::string display_name;
    std::string plugin_id;
    std::string plugin_version;
    std::string abi_version;
    std::uint32_t contract_version = 1;
    std::string adapter_id;
    std::string adapter_version;
    std::string dataset_mapping_id;
    std::string input_mode;
    std::string streaming_mode;
    std::vector<Pin> inputs;
    std::vector<Pin> outputs;
    NodeMetadata metadata;
    ControlSpec control;
    LanguageNodeSpec language;
    simulation::NodeExecutionSpec execution;
    NodeActivationMode activation_mode = NodeActivationMode::kExecAction;

    [[nodiscard]] const Pin* find_pin(std::string_view pin_id) const noexcept;
    [[nodiscard]] Pin* find_pin(std::string_view pin_id) noexcept;
    [[nodiscard]] bool operator==(const Node& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const Node& rhs) const noexcept { return !(*this == rhs); }
};

void to_json(nlohmann::json& j, const NodeMetadata& metadata);
void from_json(const nlohmann::json& j, NodeMetadata& metadata);
void to_json(nlohmann::json& j, const ControlSpec& control);
void from_json(const nlohmann::json& j, ControlSpec& control);
void to_json(nlohmann::json& j, const Node& node);
void from_json(const nlohmann::json& j, Node& node);

}  // namespace blueprint
}  // namespace openocean
