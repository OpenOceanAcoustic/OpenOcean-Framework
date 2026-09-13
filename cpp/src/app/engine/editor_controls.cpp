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
#include "bindings.hpp"
#include "catalog.hpp"
#include "diagnostics.hpp"
#include "document.hpp"
#include "editor.hpp"
#include "openocean/app/openocean_engine.hpp"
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
#include "preparation.hpp"
#include "projects.hpp"
#include "resources.hpp"
#include "sessions.hpp"
#include "snapshot.hpp"
#include "templates.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<GraphMutationResult> GraphEditor::create_value_control_for_socket(
    const CreateValueControlRequest& request) {
    if (request.session_id.empty()) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kFieldMissing, "socket-control requires session_id", "session_id",
                       "Create a session before mutating graph sockets."));
    }
    if (request.target_node_id.empty() || request.target_pin_id.empty() ||
        request.target_field.empty()) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kFieldMissing, "socket-control requires target node, pin, and field",
            "target", "Provide target_node_id, target_pin_id, and target_field."));
    }

    auto templates = preparation.list_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());

    auto edit = sessions.begin_edit(request.session_id);
    if (edit.is_error()) return Result<GraphMutationResult>::Error(edit.status());

    auto* target_node = edit.value().document.graph.find_node(request.target_node_id);
    if (target_node == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kPluginNotFound, "target node does not exist: " + request.target_node_id,
            "target_node_id", "Create or load the target plugin node first."));
    }
    auto* target_pin = target_node->find_pin(request.target_pin_id);
    if (target_pin == nullptr || target_pin->direction != blueprint::PinDirection::kInput) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument, "target pin is not an input pin",
                       "target_pin_id", "Connect value controls to plugin input field sockets."));
    }
    const auto* socket = find_socket(templates.value(), *target_node, request.target_pin_id,
                                     request.target_field, SocketDirection::kInput);
    if (socket == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "target field socket is not declared by the node template",
            "target_field", "Use a field path exported by the plugin editor schema."));
    }
    if (target_field_already_bound(edit.value().document.graph, request.target_node_id,
                                   request.target_pin_id, request.target_field)) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "target field socket is already connected", "target_field",
            "Remove the existing edge before connecting another value source."));
    }

    auto kind = request.control_kind == SocketValueKind::kAuto ? infer_value_kind(*socket)
                                                               : request.control_kind;
    if (!value_kind_compatible(kind, *socket)) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kTypeMismatch,
                       "requested control kind is incompatible with target socket", "control_kind",
                       "Let the backend infer the control kind or choose a compatible control."));
    }
    auto value = default_value_for_kind(kind, *socket, request.value_json);
    auto value_status = validate_control_value(kind, value, *socket);
    if (!value_status.ok()) return Result<GraphMutationResult>::Error(value_status);

    const auto control_id =
        unique_node_id(edit.value().document.graph,
                       "control-" + request.target_node_id + "-" + request.target_field);
    const auto edge_id = unique_edge_id(edit.value().document.graph,
                                        "edge-" + control_id + "-to-" + request.target_node_id);
    const auto manifest_node_id = manifest_node_for_value_kind(kind);
    auto control = make_value_control_node(
        control_id, manifest_node_id,
        std::string(socket->display_name.empty() ? socket->field_path : socket->display_name) +
            " Control",
        target_node->metadata.position_x - 260.0, target_node->metadata.position_y + 24.0);
    auto edge = make_field_binding_edge(edge_id, control.id, "value", request.target_node_id,
                                        request.target_pin_id, "value", request.target_field);

    Json payload = Json{{"value", std::move(value)}};
    if (kind == SocketValueKind::kEnum) payload["options"] = socket->enum_values;

    GraphPatch patch;
    GraphPatchOperation add_node;
    add_node.kind = GraphPatchKind::kAddNode;
    add_node.node = std::move(control);
    patch.operations.push_back(std::move(add_node));
    GraphPatchOperation set_payload;
    set_payload.kind = GraphPatchKind::kSetNodePayloadJson;
    set_payload.node_id = control_id;
    set_payload.payload_json = payload.dump();
    patch.operations.push_back(std::move(set_payload));
    GraphPatchOperation add_edge;
    add_edge.kind = GraphPatchKind::kAddEdge;
    add_edge.edge = std::move(edge);
    patch.operations.push_back(std::move(add_edge));

    patch.expected_revision = edit.value().document.revision;
    auto status = apply_graph_patch(edit.value(), patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);

    GraphMutationResult result;
    result.session = edit.value().summary;
    result.created_node_id = control_id;
    result.created_edge_id = edge_id;
    result.graph_json = edit.value().document.graph.to_json();
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> GraphEditor::create_sink_for_socket(
    const CreateSocketSinkRequest& request) {
    if (request.session_id.empty()) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kFieldMissing, "socket-sink requires session_id", "session_id",
                       "Create a session before mutating graph sockets."));
    }
    if (request.source_node_id.empty() || request.source_pin_id.empty() ||
        request.source_field.empty()) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kFieldMissing, "socket-sink requires source node, pin, and field",
                       "source", "Provide source_node_id, source_pin_id, and source_field."));
    }
    if (!request.path.empty() && unsafe_relative_path(request.path)) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "socket sink path must be a safe relative artifact path",
            "path", "Use a relative file name under the run artifact directory."));
    }

    auto templates = preparation.list_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());

    auto edit = sessions.begin_edit(request.session_id);
    if (edit.is_error()) return Result<GraphMutationResult>::Error(edit.status());

    auto* source_node = edit.value().document.graph.find_node(request.source_node_id);
    if (source_node == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kPluginNotFound, "source node does not exist: " + request.source_node_id,
            "source_node_id", "Create or load the source plugin node first."));
    }
    auto* source_pin = source_node->find_pin(request.source_pin_id);
    if (source_pin == nullptr || source_pin->direction != blueprint::PinDirection::kOutput) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument, "source pin is not an output pin",
                       "source_pin_id", "Connect sinks to plugin output field sockets."));
    }
    const auto* socket = find_socket(templates.value(), *source_node, request.source_pin_id,
                                     request.source_field, SocketDirection::kOutput);
    if (socket == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "source field socket is not declared by the node template",
            "source_field", "Use a field path exported by the plugin editor schema."));
    }
    auto sink_status = validate_sink_kind(request.sink_kind, *socket);
    if (!sink_status.ok()) return Result<GraphMutationResult>::Error(sink_status);

    const auto sink_id = unique_node_id(
        edit.value().document.graph, "sink-" + request.source_node_id + "-" + request.source_field);
    const auto edge_id = unique_edge_id(edit.value().document.graph,
                                        "edge-" + request.source_node_id + "-to-" + sink_id);
    auto sink = make_sink_node(sink_id, request.sink_kind, source_node->metadata.position_x + 420.0,
                               source_node->metadata.position_y + 24.0);
    const auto target_pin = input_pin_for_sink_kind(request.sink_kind);
    auto edge = make_field_binding_edge(edge_id, request.source_node_id, request.source_pin_id,
                                        sink.id, target_pin, request.source_field, "value");

    Json payload = Json::object();
    payload["path"] = request.path.empty() ? default_sink_path(*socket, request.sink_kind)
                                           : request.path.generic_string();

    GraphPatch patch;
    GraphPatchOperation add_node;
    add_node.kind = GraphPatchKind::kAddNode;
    add_node.node = std::move(sink);
    patch.operations.push_back(std::move(add_node));
    GraphPatchOperation set_payload;
    set_payload.kind = GraphPatchKind::kSetNodePayloadJson;
    set_payload.node_id = sink_id;
    set_payload.payload_json = payload.dump();
    patch.operations.push_back(std::move(set_payload));
    GraphPatchOperation add_edge;
    add_edge.kind = GraphPatchKind::kAddEdge;
    add_edge.edge = std::move(edge);
    patch.operations.push_back(std::move(add_edge));

    patch.expected_revision = edit.value().document.revision;
    auto status = apply_graph_patch(edit.value(), patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);

    GraphMutationResult result;
    result.session = edit.value().summary;
    result.created_node_id = sink_id;
    result.created_edge_id = edge_id;
    result.graph_json = edit.value().document.graph.to_json();
    return Result<GraphMutationResult>::Ok(std::move(result));
}

}  // namespace openocean::app::engine
