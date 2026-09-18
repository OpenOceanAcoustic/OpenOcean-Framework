#pragma once
/// @file execution_plan.hpp
/// @brief Compile-only execution plan emitted from a Blueprint Graph.

#include <cstdint>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/blueprint/edge.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/blueprint/node.hpp"
#include "openocean/contracts/field_binding.hpp"
#include "openocean/simulation/contracts.hpp"

namespace openocean {
namespace compiler {

struct PlanPinContract {
    std::string pin_id;
    std::string schema_id;
    std::uint32_t contract_version = 1;
    std::string type_id;
    std::string adapter_id;
    std::string dataset_mapping_id;
    blueprint::PinKind kind = blueprint::PinKind::kData;
    blueprint::ExecPinSemantics exec{};
    // Immutable registered schema, including exact dependency descriptor bytes.
    std::string contract_schema_json{};

    [[nodiscard]] bool operator==(const PlanPinContract& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const PlanPinContract& rhs) const noexcept {
        return !(*this == rhs);
    }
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
    [[nodiscard]] bool operator!=(const PlanConnectionContract& rhs) const noexcept {
        return !(*this == rhs);
    }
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
    blueprint::LanguageNodeSpec language;
    simulation::NodeExecutionSpec execution;
    blueprint::NodeActivationMode activation_mode = blueprint::NodeActivationMode::kExecAction;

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

struct CompiledControlSuccessor {
    std::string edge_id;
    std::string source_node_id;
    std::string source_pin_id;
    std::string target_node_id;
    std::string target_pin_id;

    [[nodiscard]] bool operator==(const CompiledControlSuccessor&) const = default;
};

enum class OutcomeRouteKind : std::uint8_t {
    kExplicitSuccessor = 0,
    kGraphFailed,
    kActivationComplete,
};

[[nodiscard]] std::string_view to_string(OutcomeRouteKind kind) noexcept;
[[nodiscard]] OutcomeRouteKind outcome_route_kind_from_string(std::string_view text) noexcept;

struct CompiledOutcomeRoute {
    std::string source_node_id;
    std::string source_pin_id;
    std::string outcome_id;
    blueprint::ExecOutcomeClass outcome_class = blueprint::ExecOutcomeClass::kNone;
    OutcomeRouteKind route_kind = OutcomeRouteKind::kActivationComplete;
    std::string successor_edge_id;
    std::string target_node_id;
    std::string target_pin_id;

    [[nodiscard]] bool operator==(const CompiledOutcomeRoute&) const = default;
};

struct CompiledLoop {
    std::string node_id;
    blueprint::ControlNodeKind kind = blueprint::ControlNodeKind::kNone;
    std::uint64_t max_iterations = 0;
    std::uint64_t max_elapsed_ms = 0;
    std::string parameter_pin_id;
    std::string condition_pin_id;
    std::string body_pin_id;
    std::string continue_pin_id = "continue";
    std::string break_pin_id = "break";
    std::string completed_pin_id = "completed";

    [[nodiscard]] bool operator==(const CompiledLoop&) const = default;
};

struct CompiledParallelGroup {
    std::string group_id;
    std::string fork_node_id;
    std::string join_node_id;
    std::vector<std::string> branch_ids;

    [[nodiscard]] bool operator==(const CompiledParallelGroup&) const = default;
};

struct CompiledControlFlow {
    std::string entry_node_id;
    std::vector<CompiledControlSuccessor> successors;
    std::vector<CompiledLoop> loops;
    std::vector<CompiledParallelGroup> parallel_groups;
    std::vector<CompiledOutcomeRoute> outcome_routes;

    [[nodiscard]] bool empty() const noexcept {
        return entry_node_id.empty() && successors.empty() && loops.empty() && parallel_groups.empty() &&
               outcome_routes.empty();
    }
    [[nodiscard]] bool operator==(const CompiledControlFlow&) const = default;
};

struct CompiledCallablePortBinding {
    std::string public_pin_id;
    blueprint::PinDirection direction = blueprint::PinDirection::kInput;
    blueprint::PinKind kind = blueprint::PinKind::kData;
    std::string schema_id;
    std::string type_id;
    std::string internal_node_id;
    std::string internal_pin_id;
    std::string field_path;  // legacy authoring DTO
    core::FieldPath path{};

    [[nodiscard]] bool operator==(const CompiledCallablePortBinding&) const = default;
};

struct CompiledCallable {
    std::string asset_id;
    std::string asset_digest;
    blueprint::FunctionSignature signature;
    std::vector<PlanNode> nodes;
    std::vector<PlanEdge> edges;
    std::vector<std::string> topological_order;
    std::vector<blueprint::StateCellSpec> state_cells;
    blueprint::GraphExecutionModel execution_model = blueprint::GraphExecutionModel::kDataflow;
    CompiledControlFlow control_flow;
    std::map<std::string, nlohmann::json> node_payloads;
    std::vector<CompiledCallablePortBinding> public_bindings;
    std::uint32_t max_call_depth = 64;
    [[nodiscard]] bool operator==(const CompiledCallable&) const = default;
};

struct PlanCallSite {
    std::string node_id;
    std::string target_asset_id;
    std::string interface_asset_id;
    std::string method_id;
    std::string asset_id{};
    [[nodiscard]] bool operator==(const PlanCallSite&) const = default;
};

struct CompiledPackageDependency {
    std::string plugin_id;
    std::string plugin_version;
    std::string package_digest;
    std::string interface_hash;

    [[nodiscard]] bool operator==(const CompiledPackageDependency&) const = default;
};

struct CompositeCallSite {
    std::string node_id;
    std::string plugin_id;
    std::string plugin_version;
    std::string package_digest;
    std::string root_asset_id;
    std::string dependency_lock_digest;
    std::vector<CompiledPackageDependency> dependencies;
    std::uint32_t max_call_depth = 64;

    [[nodiscard]] bool operator==(const CompositeCallSite&) const = default;
    std::string asset_id{};  // owner asset; node_id remains local
};

struct CompiledInterfaceBinding {
    std::string interface_asset_id;
    std::string method_id;
    std::string implementation_asset_id;
    std::string implementation_digest;
    [[nodiscard]] bool operator==(const CompiledInterfaceBinding&) const = default;
};

struct LanguageProgram {
    std::string root_asset_id;
    std::string digest;
    std::vector<CompiledCallable> callables;
    std::vector<PlanCallSite> call_sites;
    std::vector<CompositeCallSite> composite_call_sites;
    std::vector<CompiledInterfaceBinding> interface_bindings;
    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] bool operator==(const LanguageProgram&) const = default;
};

struct ExecutionPlan {
    std::string id;
    std::string graph_id;
    std::uint32_t version = 0;
    std::string blueprint_authoring_digest;
    std::string blueprint_digest;
    std::uint64_t blueprint_revision = 0;
    blueprint::GraphExecutionModel execution_model = blueprint::GraphExecutionModel::kDataflow;
    std::uint32_t context_schema_version = 0;
    blueprint::GraphControlPolicy control_policy;
    std::vector<PlanNode> nodes;
    std::vector<PlanEdge> edges;
    std::vector<std::string> topological_order;
    simulation::SimulationSpec simulation;
    LanguageProgram language;
    CompiledControlFlow control_flow;

    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] bool operator==(const ExecutionPlan& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const ExecutionPlan& rhs) const noexcept {
        return !(*this == rhs);
    }

    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] static ExecutionPlan from_json(std::string_view json_text);
};

void to_json(nlohmann::json& j, const PlanPinContract& pin);
void from_json(const nlohmann::json& j, PlanPinContract& pin);
void to_json(nlohmann::json& j, const PlanConnectionContract& connection);
void from_json(const nlohmann::json& j, PlanConnectionContract& connection);
void to_json(nlohmann::json& j, const PlanNode& node);
void from_json(const nlohmann::json& j, PlanNode& node);
void to_json(nlohmann::json& j, const PlanEdge& edge);
void from_json(const nlohmann::json& j, PlanEdge& edge);
void to_json(nlohmann::json& j, const CompiledControlSuccessor& value);
void from_json(const nlohmann::json& j, CompiledControlSuccessor& value);
void to_json(nlohmann::json& j, const CompiledOutcomeRoute& value);
void from_json(const nlohmann::json& j, CompiledOutcomeRoute& value);
void to_json(nlohmann::json& j, const CompiledLoop& value);
void from_json(const nlohmann::json& j, CompiledLoop& value);
void to_json(nlohmann::json& j, const CompiledParallelGroup& value);
void from_json(const nlohmann::json& j, CompiledParallelGroup& value);
void to_json(nlohmann::json& j, const CompiledControlFlow& value);
void from_json(const nlohmann::json& j, CompiledControlFlow& value);
void to_json(nlohmann::json& j, const CompiledCallable& value);
void from_json(const nlohmann::json& j, CompiledCallable& value);
void to_json(nlohmann::json& j, const CompiledCallablePortBinding& value);
void from_json(const nlohmann::json& j, CompiledCallablePortBinding& value);
void to_json(nlohmann::json& j, const PlanCallSite& value);
void from_json(const nlohmann::json& j, PlanCallSite& value);
void to_json(nlohmann::json& j, const CompiledPackageDependency& value);
void from_json(const nlohmann::json& j, CompiledPackageDependency& value);
void to_json(nlohmann::json& j, const CompositeCallSite& value);
void from_json(const nlohmann::json& j, CompositeCallSite& value);
void to_json(nlohmann::json& j, const CompiledInterfaceBinding& value);
void from_json(const nlohmann::json& j, CompiledInterfaceBinding& value);
void to_json(nlohmann::json& j, const LanguageProgram& value);
void from_json(const nlohmann::json& j, LanguageProgram& value);
void to_json(nlohmann::json& j, const ExecutionPlan& plan);
void from_json(const nlohmann::json& j, ExecutionPlan& plan);

}  // namespace compiler
}  // namespace openocean
