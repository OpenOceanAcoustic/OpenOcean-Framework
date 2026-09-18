#include <cstddef>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>

#include "bindings.hpp"
#include "diagnostics.hpp"
#include "editor.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/blueprint/document.hpp"
#include "openocean/contracts/domain_contract.hpp"
#include "sessions.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<GraphMutationResult> GraphEditor::update_node_field_value(
    const UpdateNodeFieldValueRequest& request) {
    auto path = request_field_path(request.path, request.field_path);
    if (!path.ok()) return Result<GraphMutationResult>::Error(path.status());

    auto templates = list_blueprint_node_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());
    auto edit = sessions.begin_edit(request.session_id);
    if (edit.is_error()) return Result<GraphMutationResult>::Error(edit.status());
    auto document = Result<blueprint::BlueprintDocument>::Ok(edit.value().document);
    const auto* node = document.value().graph.find_node(request.node_id);
    if (node == nullptr || find_socket(templates.value(), *node, request.pin_id, path.value(),
                                       SocketDirection::kInput) == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "input field is not declared by the node template",
            "field_path", "Use an editable input socket from the template catalog."));
    }
    if (request.value && !request.value_json.empty())
        return Result<GraphMutationResult>::Error(
            Status::Error(ErrorCode::kInvalidArgument, "dual value representations are forbidden"));
    auto decoded = request.value ? Result<nlohmann::json>::Ok(*request.value)
                                 : contracts::parse_contract_json(request.value_json);
    if (!decoded.ok()) return Result<GraphMutationResult>::Error(decoded.status());
    Json value = decoded.value();
    Json payload = Json::object();
    const auto existing = document.value().node_payloads.find(request.node_id);
    if (existing != document.value().node_payloads.end()) payload = existing->second;
    auto assigned = write_json_path(payload, path.value(), value);
    if (!assigned.ok()) return Result<GraphMutationResult>::Error(assigned);
    GraphPatch patch;
    patch.expected_revision = document.value().revision;
    GraphPatchOperation operation;
    operation.kind = GraphPatchKind::kSetNodePayloadJson;
    operation.node_id = request.node_id;
    operation.payload = payload;
    patch.operations.push_back(std::move(operation));
    auto status = apply_graph_patch(edit.value(), patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    GraphMutationResult result;
    result.graph = edit.value().document.graph;
    result.session = edit.value().summary;
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> GraphEditor::remove_blueprint_connection(const std::string& session_id,
                                                                     const std::string& edge_id) {
    auto edit = sessions.begin_edit(session_id);
    if (edit.is_error()) return Result<GraphMutationResult>::Error(edit.status());
    auto document = Result<blueprint::BlueprintDocument>::Ok(edit.value().document);
    if (document.value().graph.find_edge(edge_id) == nullptr) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument, "connection edge does not exist", "edge_id",
                       "Refresh the graph before removing a connection."));
    }
    GraphPatch patch;
    patch.expected_revision = document.value().revision;
    GraphPatchOperation operation;
    operation.kind = GraphPatchKind::kRemoveEdge;
    operation.edge_id = edge_id;
    patch.operations.push_back(std::move(operation));
    auto status = apply_graph_patch(edit.value(), patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    GraphMutationResult result;
    result.graph = edit.value().document.graph;
    result.session = edit.value().summary;
    return Result<GraphMutationResult>::Ok(std::move(result));
}

}  // namespace openocean::app::engine
