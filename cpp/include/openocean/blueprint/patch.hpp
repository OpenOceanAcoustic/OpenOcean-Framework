#pragma once
/// @file patch.hpp
/// @brief Atomic, revision-aware BlueprintDocument mutation contract.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "document.hpp"
#include "openocean/contracts/field_binding.hpp"

namespace openocean::blueprint {

enum class GraphPatchKind : std::uint8_t {
    kAddNode = 0,
    kUpdateNode,
    kRemoveNode,
    kAddEdge,
    kRemoveEdge,
    kSetNodePayloadJson,
    kSetEdgeFieldBindings,
    kSetGraphMetadata,
    kSetNodeMetadata,
    kSetExecutionModel,
};

struct GraphPatchOperation {
    GraphPatchKind kind = GraphPatchKind::kAddNode;
    Node node;
    Edge edge;
    GraphMetadata metadata;
    NodeMetadata node_metadata;
    std::string node_id;
    std::string edge_id;
    std::string payload_json;  // Legacy DTO only.
    std::vector<contracts::FieldBinding> field_bindings;
    GraphExecutionModel execution_model = GraphExecutionModel::kDataflow;
    std::optional<nlohmann::json> payload{};
};

struct GraphPatch {
    std::optional<std::uint64_t> expected_revision;
    std::vector<GraphPatchOperation> operations;
};

struct GraphPatchResult {
    BlueprintDocument document;
    bool changed = false;
};

[[nodiscard]] Result<GraphPatchResult> apply_patch(const BlueprintDocument& document,
                                                   const GraphPatch& patch);

}  // namespace openocean::blueprint
