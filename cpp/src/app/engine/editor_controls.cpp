#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>

#include "bindings.hpp"
#include "diagnostics.hpp"
#include "editor.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/blueprint/pin.hpp"
#include "openocean/io/json.hpp"
#include "preparation.hpp"
#include "sessions.hpp"
#include "templates.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<GraphMutationResult> GraphEditor::create_value_control_for_socket(
    const CreateValueControlRequest& request) {
    auto target_path = request_field_path(request.target_path, request.target_field);
    if (!target_path.ok()) return Result<GraphMutationResult>::Error(target_path.status());

    if (request.session_id.empty()) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kFieldMissing, "socket-control requires session_id", "session_id",
                       "Create a session before mutating graph sockets."));
    }
    if (request.target_node_id.empty() || request.target_pin_id.empty() ||
        target_path.value().empty()) {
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
                                     target_path.value(), SocketDirection::kInput);
    if (socket == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "target field socket is not declared by the node template",
            "target_field", "Use a field path exported by the plugin editor schema."));
    }
    if (target_field_already_bound(edit.value().document.graph, request.target_node_id,
                                   request.target_pin_id, target_path.value())) {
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
    if (request.value && !request.value_json.empty())
        return Result<GraphMutationResult>::Error(Status::Error(
            ErrorCode::kInvalidArgument, "dual control value representations are forbidden"));
    auto override_value = request.value;
    if (!request.value_json.empty()) {
        auto decoded = io::parse_json(request.value_json);
        if (!decoded.ok()) return Result<GraphMutationResult>::Error(decoded.status());
        override_value = decoded.value();
    }
    auto value = default_value_for_kind(kind, *socket, override_value);
    auto value_status = validate_control_value(kind, value, *socket);
    if (!value_status.ok()) return Result<GraphMutationResult>::Error(value_status);

    const auto control_id =
        unique_node_id(edit.value().document.graph, "control-" + request.target_node_id + "-" +
                                                        target_path.value().to_json().dump());
    const auto edge_id = unique_edge_id(edit.value().document.graph,
                                        "edge-" + control_id + "-to-" + request.target_node_id);
    const auto manifest_node_id = manifest_node_for_value_kind(kind);
    auto control = make_value_control_node(
        control_id, manifest_node_id,
        std::string(socket->display_name.empty() ? socket->field_path : socket->display_name) +
            " Control",
        target_node->metadata.position_x - 260.0, target_node->metadata.position_y + 24.0);
    auto edge = make_field_binding_edge(edge_id, control.id, "value", request.target_node_id,
                                        request.target_pin_id, literal_field_path("value"),
                                        target_path.value());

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
    set_payload.payload = payload;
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
    result.graph = edit.value().document.graph;
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> GraphEditor::create_sink_for_socket(
    const CreateSocketSinkRequest& request) {
    auto source_path = request_field_path(request.source_path, request.source_field);
    if (!source_path.ok()) return Result<GraphMutationResult>::Error(source_path.status());

    if (request.session_id.empty()) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kFieldMissing, "socket-sink requires session_id", "session_id",
                       "Create a session before mutating graph sockets."));
    }
    if (request.source_node_id.empty() || request.source_pin_id.empty() ||
        source_path.value().empty()) {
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
                                     source_path.value(), SocketDirection::kOutput);
    if (socket == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "source field socket is not declared by the node template",
            "source_field", "Use a field path exported by the plugin editor schema."));
    }
    auto sink_status = validate_sink_kind(request.sink_kind, *socket);
    if (!sink_status.ok()) return Result<GraphMutationResult>::Error(sink_status);

    const auto sink_id =
        unique_node_id(edit.value().document.graph, "sink-" + request.source_node_id + "-" +
                                                        source_path.value().to_json().dump());
    const auto edge_id = unique_edge_id(edit.value().document.graph,
                                        "edge-" + request.source_node_id + "-to-" + sink_id);
    auto sink = make_sink_node(sink_id, request.sink_kind, source_node->metadata.position_x + 420.0,
                               source_node->metadata.position_y + 24.0);
    const auto target_pin = input_pin_for_sink_kind(request.sink_kind);
    auto edge =
        make_field_binding_edge(edge_id, request.source_node_id, request.source_pin_id, sink.id,
                                target_pin, source_path.value(), literal_field_path("value"));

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
    set_payload.payload = payload;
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
    result.graph = edit.value().document.graph;
    return Result<GraphMutationResult>::Ok(std::move(result));
}

}  // namespace openocean::app::engine
