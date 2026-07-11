#pragma once
/// @file execution_plan.hpp
/// @brief Compile-only execution plan emitted from a Blueprint Graph.

#include "openocean/blueprint/edge.hpp"
#include "openocean/blueprint/node.hpp"
#include "openocean/contracts/field_binding.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openocean {
namespace compiler {

struct PlanPinContract {
    std::string pin_id;
    std::string schema_id;
    std::uint32_t contract_version = 1;
    std::string type_id;
    std::string adapter_id;
    std::string dataset_mapping_id;

    [[nodiscard]] bool operator==(const PlanPinContract& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const PlanPinContract& rhs) const noexcept { return !(*this == rhs); }
};

enum class PlanConnectionResolution {
    kUnknown = 0,
    kDirectBinding,
    kDeclarativeMapping,
    kAdapter,
    kRejected,
};

[[nodiscard]] std::string_view to_string(PlanConnectionResolution resolution) noexcept;
[[nodiscard]] PlanConnectionResolution plan_connection_resolution_from_string(
    std::string_view text) noexcept;

struct PlanConnectionContract {
    PlanConnectionResolution resolution = PlanConnectionResolution::kUnknown;
    std::string upstream_schema_id;
    std::string upstream_schema_version;
    std::string downstream_schema_id;
    std::string downstream_schema_version;
    std::vector<contracts::FieldBinding> field_bindings;
    std::string adapter_id;
    std::string adapter_version;
    bool adapter_lossy = false;
    bool adapter_requires_confirmation = false;

    [[nodiscard]] bool operator==(const PlanConnectionContract& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const PlanConnectionContract& rhs) const noexcept { return !(*this == rhs); }
};

struct PlanNode {
    std::string node_id;
    std::string manifest_node_id;
    std::string plugin_id;
    std::string plugin_version;
    std::string abi_version;
    std::uint32_t contract_version = 1;
    std::string adapter_id;
    std::string adapter_version;
    std::string dataset_mapping_id;
    std::string input_mode;
    std::string streaming_mode;
    std::string configuration_digest;
    std::vector<PlanPinContract> inputs;
    std::vector<PlanPinContract> outputs;
    blueprint::ControlSpec control;

    [[nodiscard]] bool operator==(const PlanNode& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const PlanNode& rhs) const noexcept { return !(*this == rhs); }
};

struct PlanEdge {
    std::string edge_id;
    std::string from_node_id;
    std::string from_pin_id;
    std::string to_node_id;
    std::string to_pin_id;
    blueprint::EdgeKind kind = blueprint::EdgeKind::kData;
    std::string schema_id;
    std::uint32_t contract_version = 1;
    std::string from_type_id;
    std::string to_type_id;
    PlanConnectionContract connection;

    [[nodiscard]] bool operator==(const PlanEdge& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const PlanEdge& rhs) const noexcept { return !(*this == rhs); }
};

struct ExecutionPlan {
    std::string id;
    std::string graph_id;
    std::uint32_t version = 0;
    std::string blueprint_digest;
    std::uint64_t blueprint_revision = 0;
    std::vector<PlanNode> nodes;
    std::vector<PlanEdge> edges;
    std::vector<std::string> topological_order;

    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] bool operator==(const ExecutionPlan& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const ExecutionPlan& rhs) const noexcept { return !(*this == rhs); }

    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] static ExecutionPlan from_json(std::string_view json_text) noexcept;
};

void to_json(nlohmann::json& j, const PlanPinContract& pin);
void from_json(const nlohmann::json& j, PlanPinContract& pin);
void to_json(nlohmann::json& j, const PlanConnectionContract& connection);
void from_json(const nlohmann::json& j, PlanConnectionContract& connection);
void to_json(nlohmann::json& j, const PlanNode& node);
void from_json(const nlohmann::json& j, PlanNode& node);
void to_json(nlohmann::json& j, const PlanEdge& edge);
void from_json(const nlohmann::json& j, PlanEdge& edge);
void to_json(nlohmann::json& j, const ExecutionPlan& plan);
void from_json(const nlohmann::json& j, ExecutionPlan& plan);

}  // namespace compiler
}  // namespace openocean
