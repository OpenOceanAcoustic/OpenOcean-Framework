#include "openocean/app/openocean_engine.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "../composite_package_service.hpp"
#include "openocean/command/command_runtime.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/nodes/builtin_nodes.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/process/protocol_worker_runtime.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"

#include "diagnostics.hpp"
#include "snapshot.hpp"
#include "document.hpp"
#include "catalog.hpp"
#include "resources.hpp"
#include "templates.hpp"
#include "bindings.hpp"
#include "preparation.hpp"
#include "sessions.hpp"
#include "projects.hpp"
#include "editor.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<GraphMutationResult> GraphEditor::connect_blueprint_sockets(
    const ConnectBlueprintSocketsRequest& request) {
    auto templates = list_blueprint_node_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());
    auto document_text = sessions.export_blueprint_document_json(request.session_id);
    if (document_text.is_error()) return Result<GraphMutationResult>::Error(document_text.status());
    auto document = blueprint::BlueprintDocument::from_json(document_text.value());
    if (document.is_error()) return Result<GraphMutationResult>::Error(document.status());
    const auto* source = document.value().graph.find_node(request.source_node_id);
    const auto* target = document.value().graph.find_node(request.target_node_id);
    if (source == nullptr || target == nullptr) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kPluginNotFound, "socket endpoint node does not exist", "node_id",
                       "Create both nodes before connecting their sockets."));
    }
    const auto* source_socket = find_socket(templates.value(), *source, request.source_pin_id,
                                            request.source_field, SocketDirection::kOutput);
    const auto* target_socket = find_socket(templates.value(), *target, request.target_pin_id,
                                            request.target_field, SocketDirection::kInput);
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
                                   request.target_pin_id, request.target_field)) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument, "target field socket is already connected",
                       "target_field", "Remove the existing connection first."));
    }
    const auto edge_id = unique_edge_id(
        document.value().graph, "edge-" + request.source_node_id + "-to-" + request.target_node_id);
    auto edge = make_field_binding_edge(edge_id, request.source_node_id, request.source_pin_id,
                                        request.target_node_id, request.target_pin_id,
                                        request.source_field, request.target_field);
    GraphPatch patch;
    patch.expected_revision = document.value().revision;
    GraphPatchOperation operation;
    operation.kind = GraphPatchKind::kAddEdge;
    operation.edge = std::move(edge);
    patch.operations.push_back(std::move(operation));
    auto status = apply_graph_patch(request.session_id, patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    GraphMutationResult result;
    result.created_edge_id = edge_id;
    auto graph = sessions.export_graph_json(request.session_id);
    result.graph_json = graph.ok() ? graph.value() : std::string{};
    for (const auto& session : sessions.list_sessions())
        if (session.session_id == request.session_id) result.session = session;
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> GraphEditor::connect_exec_sockets(
    const ConnectExecSocketsRequest& request) {
    auto document_text = sessions.export_blueprint_document_json(request.session_id);
    if (!document_text.ok()) return Result<GraphMutationResult>::Error(document_text.status());
    auto document = blueprint::BlueprintDocument::from_json(document_text.value());
    if (!document.ok()) return Result<GraphMutationResult>::Error(document.status());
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
    const auto status = apply_graph_patch(request.session_id, patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    GraphMutationResult result;
    result.created_edge_id = edge_id;
    auto graph = sessions.export_graph_json(request.session_id);
    result.graph_json = graph.ok() ? graph.value() : std::string{};
    for (const auto& session : sessions.list_sessions()) {
        if (session.session_id == request.session_id) result.session = session;
    }
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> GraphEditor::connect_compatible_fields(
    const ConnectCompatibleFieldsRequest& request) {
    if (request.session_id.empty() || request.source_node_id.empty() ||
        request.target_node_id.empty() || request.source_node_id == request.target_node_id) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "session_id and two distinct endpoint nodes are required",
            "node_id", "Select an upstream node and a distinct downstream node."));
    }
    auto templates = list_blueprint_node_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());
    auto document_text = sessions.export_blueprint_document_json(request.session_id);
    if (document_text.is_error()) {
        return Result<GraphMutationResult>::Error(document_text.status());
    }
    auto document = blueprint::BlueprintDocument::from_json(document_text.value());
    if (document.is_error()) return Result<GraphMutationResult>::Error(document.status());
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

    std::vector<blueprint::Edge> candidate_edges;
    std::size_t binding_count = 0;
    for (const auto& output : source_template->sockets) {
        if (output.direction != SocketDirection::kOutput || !output.connectable) continue;
        for (const auto& input : target_template->sockets) {
            if (input.direction != SocketDirection::kInput || !input.connectable ||
                input.field_path != output.field_path ||
                !socket_contracts_compatible(output, input) ||
                target_field_already_bound(document.value().graph, request.target_node_id,
                                           input.pin_id, input.field_path)) {
                continue;
            }
            auto edge = std::find_if(
                candidate_edges.begin(), candidate_edges.end(), [&](const blueprint::Edge& item) {
                    return item.from_pin_id == output.pin_id && item.to_pin_id == input.pin_id;
                });
            if (edge == candidate_edges.end()) {
                const auto edge_id = unique_edge_id(
                    document.value().graph, "edge-" + request.source_node_id + "-to-" +
                                                request.target_node_id + "-" + output.pin_id +
                                                "-to-" + input.pin_id + "-compatible");
                candidate_edges.push_back(make_field_binding_edge(
                    edge_id, request.source_node_id, output.pin_id, request.target_node_id,
                    input.pin_id, output.field_path, input.field_path));
            } else {
                contracts::FieldBinding binding;
                binding.target_field = input.field_path;
                binding.source = contracts::BindingSource::upstream_field(request.source_node_id,
                                                                          output.field_path);
                edge->field_bindings.push_back(std::move(binding));
            }
            ++binding_count;
            break;
        }
    }
    if (binding_count == 0U) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kTypeMismatch, "no unconnected same-name fields have compatible contracts",
            "field_bindings", "Connect one field manually or insert an explicit adapter plugin."));
    }

    GraphPatch patch;
    patch.expected_revision = document.value().revision;
    const auto first_edge_id = candidate_edges.front().id;
    for (auto& edge : candidate_edges) {
        GraphPatchOperation operation;
        operation.kind = GraphPatchKind::kAddEdge;
        operation.edge = std::move(edge);
        patch.operations.push_back(std::move(operation));
    }
    auto status = apply_graph_patch(request.session_id, patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    GraphMutationResult result;
    result.created_edge_id = first_edge_id;
    result.affected_binding_count = binding_count;
    auto graph = sessions.export_graph_json(request.session_id);
    result.graph_json = graph.ok() ? graph.value() : std::string{};
    for (const auto& session : sessions.list_sessions()) {
        if (session.session_id == request.session_id) result.session = session;
    }
    return Result<GraphMutationResult>::Ok(std::move(result));
}


}  // namespace openocean::app::engine
