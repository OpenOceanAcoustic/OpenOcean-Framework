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
#include "sessions.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<GraphMutationResult> GraphEditor::update_node_field_value(
    const UpdateNodeFieldValueRequest& request) {
    if (request.field_path.empty() || request.field_path.find('\0') != std::string::npos) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "field_path must be a non-empty safe dotted path",
            "field_path", "Use a field path declared by the plugin schema."));
    }
    auto templates = list_blueprint_node_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());
    auto edit = sessions.begin_edit(request.session_id);
    if (edit.is_error()) return Result<GraphMutationResult>::Error(edit.status());
    auto document = Result<blueprint::BlueprintDocument>::Ok(edit.value().document);
    const auto* node = document.value().graph.find_node(request.node_id);
    if (node == nullptr || find_socket(templates.value(), *node, request.pin_id, request.field_path,
                                       SocketDirection::kInput) == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "input field is not declared by the node template",
            "field_path", "Use an editable input socket from the template catalog."));
    }
    Json value = Json::parse(request.value_json, nullptr, false);
    if (value.is_discarded()) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kJsonSyntax, "field value is not valid JSON", "value",
                       "Send the editor value as valid JSON."));
    }
    Json payload = Json::object();
    const auto existing = document.value().node_payloads.find(request.node_id);
    if (existing != document.value().node_payloads.end()) payload = existing->second;
    Json* cursor = &payload;
    std::size_t begin = 0;
    while (true) {
        const auto end = request.field_path.find('.', begin);
        const auto part = request.field_path.substr(begin, end - begin);
        if (part.empty()) {
            return Result<GraphMutationResult>::Error(
                app_status(ErrorCode::kInvalidArgument, "field_path contains an empty segment",
                           "field_path", "Use dot-separated object field names."));
        }
        if (end == std::string::npos) {
            (*cursor)[part] = std::move(value);
            break;
        }
        auto& next = (*cursor)[part];
        if (next.is_null()) next = Json::object();
        if (!next.is_object()) {
            return Result<GraphMutationResult>::Error(app_status(
                ErrorCode::kTypeMismatch, "field_path traverses a non-object value", "field_path",
                "Replace the parent value with an object or use a valid leaf path."));
        }
        cursor = &next;
        begin = end + 1;
    }
    GraphPatch patch;
    patch.expected_revision = document.value().revision;
    GraphPatchOperation operation;
    operation.kind = GraphPatchKind::kSetNodePayloadJson;
    operation.node_id = request.node_id;
    operation.payload_json = payload.dump();
    patch.operations.push_back(std::move(operation));
    auto status = apply_graph_patch(edit.value(), patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    GraphMutationResult result;
    result.graph_json = edit.value().document.graph.to_json();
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
    result.graph_json = edit.value().document.graph.to_json();
    result.session = edit.value().summary;
    return Result<GraphMutationResult>::Ok(std::move(result));
}

}  // namespace openocean::app::engine
