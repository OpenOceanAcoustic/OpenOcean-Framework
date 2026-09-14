#include "openocean/blueprint/patch.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>

#include "openocean/contracts/domain_contract.hpp"

namespace openocean::blueprint {
namespace {

[[nodiscard]] Status patch_error(ErrorCode code, std::string message, std::string field_path,
                                 std::string suggestion) {
    return Status::Error(code, std::move(message), "blueprint.patch", {}, {}, std::move(field_path),
                         std::move(suggestion));
}

}  // namespace

Result<GraphPatchResult> apply_patch(const BlueprintDocument& document, const GraphPatch& patch) {
    if (patch.expected_revision.has_value() && *patch.expected_revision != document.revision) {
        return Result<GraphPatchResult>::Error(
            patch_error(ErrorCode::kInvalidArgument,
                        "Blueprint patch revision conflicts with the current document",
                        "patch.expected_revision",
                        "Reload the Blueprint document and retry against its current revision."));
    }

    auto candidate = document;
    for (const auto& op : patch.operations) {
        switch (op.kind) {
            case GraphPatchKind::kAddNode:
                if (!candidate.graph.add_node(op.node)) {
                    return Result<GraphPatchResult>::Error(
                        patch_error(ErrorCode::kInvalidArgument, "failed to add node",
                                    "patch.operations.node", "Use a non-empty unique node id."));
                }
                break;
            case GraphPatchKind::kUpdateNode: {
                auto* node = candidate.graph.find_node(op.node.id);
                if (node == nullptr) {
                    return Result<GraphPatchResult>::Error(patch_error(
                        ErrorCode::kPluginNotFound, "node does not exist: " + op.node.id,
                        "patch.operations.node.id", "Add the node before updating it."));
                }
                *node = op.node;
                break;
            }
            case GraphPatchKind::kRemoveNode:
                if (!candidate.graph.remove_node(op.node_id)) {
                    return Result<GraphPatchResult>::Error(patch_error(
                        ErrorCode::kPluginNotFound, "node does not exist: " + op.node_id,
                        "patch.operations.node_id", "Remove only existing nodes."));
                }
                candidate.node_payloads.erase(op.node_id);
                break;
            case GraphPatchKind::kAddEdge:
                if (!candidate.graph.add_edge(op.edge)) {
                    return Result<GraphPatchResult>::Error(
                        patch_error(ErrorCode::kInvalidArgument, "failed to add edge",
                                    "patch.operations.edge", "Use a non-empty unique edge id."));
                }
                break;
            case GraphPatchKind::kRemoveEdge:
                if (!candidate.graph.remove_edge(op.edge_id)) {
                    return Result<GraphPatchResult>::Error(patch_error(
                        ErrorCode::kPluginNotFound, "edge does not exist: " + op.edge_id,
                        "patch.operations.edge_id", "Remove only existing edges."));
                }
                break;
            case GraphPatchKind::kSetNodePayloadJson: {
                if (candidate.graph.find_node(op.node_id) == nullptr) {
                    return Result<GraphPatchResult>::Error(patch_error(
                        ErrorCode::kPluginNotFound, "node does not exist: " + op.node_id,
                        "patch.operations.node_id", "Set payload only on an existing node."));
                }
                if (op.payload && !op.payload_json.empty())
                    return Result<GraphPatchResult>::Error(Status::Error(
                        ErrorCode::kInvalidArgument, "dual payload representations are forbidden"));
                auto decoded = op.payload ? Result<nlohmann::json>::Ok(*op.payload)
                                          : contracts::parse_contract_json(op.payload_json);
                if (!decoded.ok()) {
                    return Result<GraphPatchResult>::Error(patch_error(
                        ErrorCode::kJsonSyntax, "node payload is not valid JSON",
                        "patch.operations.payload_json", "Send one valid UTF-8 JSON value."));
                }
                candidate.node_payloads[op.node_id] = std::move(decoded).value();
                break;
            }
            case GraphPatchKind::kSetEdgeFieldBindings: {
                auto edge = std::find_if(candidate.graph.edges.begin(), candidate.graph.edges.end(),
                                         [&](const auto& item) { return item.id == op.edge_id; });
                if (edge == candidate.graph.edges.end()) {
                    return Result<GraphPatchResult>::Error(patch_error(
                        ErrorCode::kPluginNotFound, "edge does not exist: " + op.edge_id,
                        "patch.operations.edge_id", "Set bindings only on an existing edge."));
                }
                edge->field_bindings = op.field_bindings;
                break;
            }
            case GraphPatchKind::kSetGraphMetadata:
                candidate.graph.metadata = op.metadata;
                break;
            case GraphPatchKind::kSetNodeMetadata: {
                auto* node = candidate.graph.find_node(op.node_id);
                if (node == nullptr) {
                    return Result<GraphPatchResult>::Error(patch_error(
                        ErrorCode::kPluginNotFound, "node does not exist: " + op.node_id,
                        "patch.operations.node_id",
                        "Set editor metadata only on an existing node."));
                }
                node->metadata = op.node_metadata;
                break;
            }
            case GraphPatchKind::kSetExecutionModel:
                candidate.graph.execution_model = op.execution_model;
                break;
        }
    }

    auto status = candidate.validate();
    if (!status.ok()) return Result<GraphPatchResult>::Error(std::move(status));
    status = candidate.refresh_content_digest();
    if (!status.ok()) return Result<GraphPatchResult>::Error(std::move(status));
    const bool changed = candidate.content_digest != document.content_digest;
    candidate.revision = changed ? document.revision + 1U : document.revision;
    return Result<GraphPatchResult>::Ok(GraphPatchResult{
        .document = std::move(candidate),
        .changed = changed,
    });
}

}  // namespace openocean::blueprint
