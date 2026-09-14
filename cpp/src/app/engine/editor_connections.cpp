#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <unordered_set>
#include <utility>
#include <vector>

#include "bindings.hpp"
#include "diagnostics.hpp"
#include "editor.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/blueprint/document.hpp"
#include "openocean/blueprint/edge.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/blueprint/node.hpp"
#include "openocean/blueprint/pin.hpp"
#include "openocean/contracts/field_binding.hpp"
#include "sessions.hpp"
#include "templates.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
namespace {
// Iterative traversal is bounded by graph size and considers only instantaneous data edges.
bool closes_data_cycle(const blueprint::Graph& graph, const std::string& source,
                       const std::string& target) {
    std::vector<std::string> pending{target};
    std::unordered_set<std::string> seen;
    while (!pending.empty()) {
        auto node = std::move(pending.back());
        pending.pop_back();
        if (node == source) return true;
        if (!seen.insert(node).second) continue;
        for (const auto& edge : graph.edges)
            if (edge.kind == blueprint::EdgeKind::kData && edge.from_node_id == node)
                pending.push_back(edge.to_node_id);
    }
    return false;
}
}  // namespace
Result<GraphMutationResult> GraphEditor::connect_blueprint_sockets(
    const ConnectBlueprintSocketsRequest& request) {
    auto source_path = request_field_path(request.source_path, request.source_field);
    if (!source_path.ok()) return Result<GraphMutationResult>::Error(source_path.status());

    auto target_path = request_field_path(request.target_path, request.target_field);
    if (!target_path.ok()) return Result<GraphMutationResult>::Error(target_path.status());

    auto templates = list_blueprint_node_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());
    auto edit = sessions.begin_edit(request.session_id);
    if (edit.is_error()) return Result<GraphMutationResult>::Error(edit.status());
    auto document = Result<blueprint::BlueprintDocument>::Ok(edit.value().document);
    const auto* source = document.value().graph.find_node(request.source_node_id);
    const auto* target = document.value().graph.find_node(request.target_node_id);
    if (source == nullptr || target == nullptr) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kPluginNotFound, "socket endpoint node does not exist", "node_id",
                       "Create both nodes before connecting their sockets."));
    }
    const auto* source_socket = find_socket(templates.value(), *source, request.source_pin_id,
                                            source_path.value(), SocketDirection::kOutput);
    const auto* target_socket = find_socket(templates.value(), *target, request.target_pin_id,
                                            target_path.value(), SocketDirection::kInput);
    if (source_socket == nullptr || target_socket == nullptr) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument, "source or target socket is not declared",
                       "socket", "Use sockets returned by the node template catalog."));
    }
    if (!source_socket->connectable || !target_socket->connectable ||
        !socket_contracts_compatible(*source_socket, *target_socket)) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kTypeMismatch, "socket value contracts are incompatible", "socket",
            "Insert an explicit adapter plugin between incompatible sockets."));
    }
    if (target_field_already_bound(document.value().graph, request.target_node_id,
                                   request.target_pin_id, target_path.value())) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument, "target field socket is already connected",
                       "target_field", "Remove the existing connection first."));
    }
    if (closes_data_cycle(document.value().graph, request.source_node_id, request.target_node_id)) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "data connection would create an instantaneous cycle",
            "connection", "Use explicit state or delay semantics for temporal feedback."));
    }
    const auto edge_id = unique_edge_id(
        document.value().graph, "edge-" + request.source_node_id + "-to-" + request.target_node_id);
    auto edge = make_field_binding_edge(edge_id, request.source_node_id, request.source_pin_id,
                                        request.target_node_id, request.target_pin_id,
                                        source_path.value(), target_path.value());
    GraphPatch patch;
    patch.expected_revision = document.value().revision;
    GraphPatchOperation operation;
    operation.kind = GraphPatchKind::kAddEdge;
    operation.edge = std::move(edge);
    patch.operations.push_back(std::move(operation));
    auto status = apply_graph_patch(edit.value(), patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    GraphMutationResult result;
    result.created_edge_id = edge_id;
    result.graph = edit.value().document.graph;
    result.session = edit.value().summary;
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> GraphEditor::connect_exec_sockets(
    const ConnectExecSocketsRequest& request) {
    auto edit = sessions.begin_edit(request.session_id);
    if (edit.is_error()) return Result<GraphMutationResult>::Error(edit.status());
    auto document = Result<blueprint::BlueprintDocument>::Ok(edit.value().document);
    if (document.value().graph.execution_model != blueprint::GraphExecutionModel::kHybridToken) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "exec connections require hybrid_token execution model",
            "execution_model", "Select hybrid_token explicitly before connecting exec sockets."));
    }
    const auto* source = document.value().graph.find_node(request.source_node_id);
    const auto* target = document.value().graph.find_node(request.target_node_id);
    if (source == nullptr || target == nullptr || source == target) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument, "exec connection endpoints are invalid",
                       "node_id", "Connect two distinct existing nodes."));
    }
    const auto* source_pin = source->find_pin(request.source_pin_id);
    const auto* target_pin = target->find_pin(request.target_pin_id);
    if (source_pin == nullptr || target_pin == nullptr ||
        source_pin->direction != blueprint::PinDirection::kOutput ||
        target_pin->direction != blueprint::PinDirection::kInput ||
        source_pin->kind != blueprint::PinKind::kExec ||
        target_pin->kind != blueprint::PinKind::kExec) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kPinTypeMismatch, "exec connection requires an exec output and exec input",
            "pin_id", "Use exec sockets returned by the backend template catalog."));
    }
    if (std::any_of(document.value().graph.edges.begin(), document.value().graph.edges.end(),
                    [&](const auto& edge) {
                        return edge.kind == blueprint::EdgeKind::kExec &&
                               edge.to_node_id == request.target_node_id &&
                               edge.to_pin_id == request.target_pin_id;
                    })) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument, "target exec socket is already connected",
                       "target_pin_id", "Remove the existing exec connection first."));
    }
    if (source->control.kind != blueprint::ControlNodeKind::kSequence &&
        std::any_of(document.value().graph.edges.begin(), document.value().graph.edges.end(),
                    [&](const auto& edge) {
                        return edge.kind == blueprint::EdgeKind::kExec &&
                               edge.from_node_id == request.source_node_id &&
                               edge.from_pin_id == request.source_pin_id;
                    })) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument,
                       "exec output already has a successor; use Flow.Sequence for ordered fan-out",
                       "source_pin_id", "Insert Flow.Sequence or remove the existing connection."));
    }

    blueprint::Edge edge;
    edge.id = unique_edge_id(document.value().graph,
                             "exec-" + request.source_node_id + "-to-" + request.target_node_id);
    edge.from_node_id = request.source_node_id;
    edge.from_pin_id = request.source_pin_id;
    edge.to_node_id = request.target_node_id;
    edge.to_pin_id = request.target_pin_id;
    edge.kind = blueprint::EdgeKind::kExec;
    const auto edge_id = edge.id;
    GraphPatch patch;
    patch.expected_revision = document.value().revision;
    GraphPatchOperation operation;
    operation.kind = GraphPatchKind::kAddEdge;
    operation.edge = std::move(edge);
    patch.operations.push_back(std::move(operation));
    const auto status = apply_graph_patch(edit.value(), patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    GraphMutationResult result;
    result.created_edge_id = edge_id;
    result.graph = edit.value().document.graph;
    result.session = edit.value().summary;
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> GraphEditor::connect_compatible_fields(
    const ConnectCompatibleFieldsRequest& request) {
    auto selections = request.selected_connections;
    for (auto& selection : selections) {
        auto source_path = request_field_path(selection.source_path, selection.source_field);
        auto target_path = request_field_path(selection.target_path, selection.target_field);
        if (!source_path.ok()) return Result<GraphMutationResult>::Error(source_path.status());
        if (!target_path.ok()) return Result<GraphMutationResult>::Error(target_path.status());
        selection.source_path = source_path.value();
        selection.target_path = target_path.value();
        selection.source_field.clear();
        selection.target_field.clear();
    }

    if (request.session_id.empty() || request.source_node_id.empty() ||
        request.target_node_id.empty() || request.source_node_id == request.target_node_id) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "session_id and two distinct endpoint nodes are required",
            "node_id", "Select an upstream node and a distinct downstream node."));
    }
    auto templates = list_blueprint_node_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());
    auto edit = sessions.begin_edit(request.session_id);
    if (edit.is_error()) return Result<GraphMutationResult>::Error(edit.status());
    auto document = Result<blueprint::BlueprintDocument>::Ok(edit.value().document);
    const auto* source = document.value().graph.find_node(request.source_node_id);
    const auto* target = document.value().graph.find_node(request.target_node_id);
    if (source == nullptr || target == nullptr) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kPluginNotFound, "compatible-field endpoint node does not exist",
                       "node_id", "Create both nodes before connecting compatible fields."));
    }

    const BlueprintNodeTemplate* source_template = nullptr;
    const BlueprintNodeTemplate* target_template = nullptr;
    for (const auto& templ : templates.value()) {
        if (source_template == nullptr && template_matches_node(templ, *source)) {
            source_template = &templ;
        }
        if (target_template == nullptr && template_matches_node(templ, *target)) {
            target_template = &templ;
        }
    }
    if (source_template == nullptr || target_template == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kPluginNotFound, "node template metadata is unavailable", "node_template",
            "Install both plugin packages before connecting their fields."));
    }

    if (request.expected_revision && *request.expected_revision != edit.value().document.revision) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "graph revision conflicts with connection analysis",
            "expected_revision", "Reload the graph and review connection choices."));
    }
    GraphMutationResult result;
    GraphPatch patch;
    patch.expected_revision = document.value().revision;
    auto graph_with_ids = document.value().graph;
    std::size_t selected_count = 0;
    for (const auto& input : target_template->sockets) {
        if (input.direction != SocketDirection::kInput || input.socket_kind != "data" ||
            !input.connectable)
            continue;
        std::vector<const BlueprintSocketDescriptor*> matches;
        for (const auto& output : source_template->sockets) {
            if (output.direction != SocketDirection::kOutput || !output.connectable ||
                output.socket_kind != "data")
                continue;
            // Legacy fields retain explicit same-path matching; contract ports use identity.
            if (!input.path.empty() && input.path != output.path) continue;
            if (socket_contracts_compatible(output, input)) matches.push_back(&output);
        }
        const bool occupied = target_field_already_bound(
            document.value().graph, request.target_node_id, input.pin_id, input.path);
        const BlueprintSocketDescriptor* chosen = nullptr;
        for (const auto& selection : selections) {
            if (selection.target_pin_id != input.pin_id || *selection.target_path != input.path)
                continue;
            ++selected_count;
            const auto found =
                std::find_if(matches.begin(), matches.end(), [&](const auto* output) {
                    return output->pin_id == selection.source_pin_id &&
                           output->path == *selection.source_path;
                });
            if (chosen || occupied || found == matches.end()) {
                return Result<GraphMutationResult>::Error(app_status(
                    ErrorCode::kInvalidArgument, "selected connection is unavailable or duplicated",
                    "selected_connections",
                    "Choose one compatible source for each unoccupied input."));
            }
            chosen = *found;
        }
        if (!chosen && !occupied && matches.size() == 1U) chosen = matches.front();
        if (matches.empty()) {
            bool adapter_found = false;
            if (!occupied) {
                for (const auto& output : source_template->sockets) {
                    if (output.direction != SocketDirection::kOutput || !output.connectable ||
                        output.socket_kind != "data")
                        continue;
                    const bool has_adapter = std::any_of(
                        templates.value().begin(), templates.value().end(),
                        [&](const auto& candidate) {
                            return candidate.node_role == "adapter" &&
                                   candidate.adapter_source_schema_id == output.schema_id &&
                                   candidate.adapter_target_schema_id == input.schema_id;
                        });
                    if (!has_adapter) continue;
                    adapter_found = true;
                    result.connection_candidates.push_back(
                        {output.pin_id, output.field_path, input.pin_id, input.field_path,
                         "adapter_required", output.path, input.path});
                }
            }
            if (!adapter_found)
                result.connection_candidates.push_back({"", "", input.pin_id, input.field_path,
                                                        occupied ? "occupied" : "incompatible",
                                                        core::FieldPath::root(), input.path});
        }
        for (const auto* output : matches) {
            result.connection_candidates.push_back({output->pin_id, output->field_path,
                                                    input.pin_id, input.field_path,
                                                    occupied           ? "occupied"
                                                    : chosen == output ? "connected"
                                                    : chosen           ? "not_selected"
                                                                       : "ambiguous",
                                                    output->path, input.path});
        }
        if (!chosen) continue;
        auto edge = make_field_binding_edge(
            unique_edge_id(graph_with_ids, "edge-" + request.source_node_id + "-to-" +
                                               request.target_node_id + "-" + chosen->pin_id +
                                               "-to-" + input.pin_id),
            request.source_node_id, chosen->pin_id, request.target_node_id, input.pin_id,
            chosen->path, input.path);
        if (result.created_edge_id.empty()) result.created_edge_id = edge.id;
        graph_with_ids.edges.push_back(edge);
        GraphPatchOperation operation;
        operation.kind = GraphPatchKind::kAddEdge;
        operation.edge = std::move(edge);
        patch.operations.push_back(std::move(operation));
        ++result.affected_binding_count;
    }
    if (selected_count != request.selected_connections.size()) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument, "selected target socket is not declared",
                       "selected_connections",
                       "Use connection candidates returned for the current graph revision."));
    }
    if (!patch.operations.empty()) {
        if (closes_data_cycle(document.value().graph, request.source_node_id,
                              request.target_node_id)) {
            return Result<GraphMutationResult>::Error(app_status(
                ErrorCode::kInvalidArgument,
                "automatic connections would create an instantaneous data cycle", "connection",
                "Use explicit state or delay semantics for temporal feedback."));
        }
        const auto status = apply_graph_patch(edit.value(), patch);
        if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    }
    result.graph = edit.value().document.graph;
    result.session = edit.value().summary;
    return Result<GraphMutationResult>::Ok(std::move(result));
}

}  // namespace openocean::app::engine
