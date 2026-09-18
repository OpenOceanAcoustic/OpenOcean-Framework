#include <algorithm>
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
#include "openocean/blueprint/graph.hpp"
#include "openocean/blueprint/node.hpp"
#include "openocean/blueprint/pin.hpp"
#include "sessions.hpp"
#include "templates.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<GraphMutationResult> GraphEditor::create_node_from_template(
    const CreateNodeFromTemplateRequest& request) {
    auto edit = sessions.begin_edit(request.session_id);
    if (edit.is_error()) return Result<GraphMutationResult>::Error(edit.status());
    return create_node_from_template(request, edit.value());
}
Result<GraphMutationResult> GraphEditor::create_node_from_template(
    const CreateNodeFromTemplateRequest& request, SessionEdit& session_edit) {
    if (request.session_id.empty() ||
        (request.template_id.empty() && !request.template_reference)) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kFieldMissing, "session_id and template_id are required",
                       "template_id", "Choose an installed node template for an active session."));
    }
    auto templates = session_edit.project_binding
                         ? list_blueprint_node_templates(session_edit.project_binding->project_id)
                         : list_blueprint_node_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());
    if (request.template_reference && !request.template_id.empty())
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument, "dual template representations are forbidden",
                       "template", "Send one template reference."));
    const auto matches = [&](const auto& item) {
        if (request.template_reference) {
            const auto& ref = *request.template_reference;
            return item.plugin_id == ref.plugin_id && item.plugin_version == ref.plugin_version &&
                   item.manifest_node_id == ref.manifest_node_id &&
                   item.target_asset_id == ref.target_asset_id;
        }
        // Explicit legacy DTO adapter: only a unique catalog match may be selected.
        return item.node_template_id == request.template_id ||
               (!item.plugin_id.empty() &&
                item.plugin_id + "@" + item.plugin_version + "::" + item.manifest_node_id ==
                    request.template_id);
    };
    if (std::count_if(templates.value().begin(), templates.value().end(), matches) > 1)
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument, "template reference is ambiguous", "template",
                       "Use the explicit plugin/version/node reference."));
    const auto templ_it = std::find_if(templates.value().begin(), templates.value().end(), matches);
    if (templ_it == templates.value().end() || templ_it->category == "compatibility") {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kPluginNotFound, "node template is not available for product authoring",
            "template_id", "Install the plugin or select a visible plugin template."));
    }
    auto document = Result<blueprint::BlueprintDocument>::Ok(session_edit.document);

    const auto* previous = request.replace_node_id.empty()
                               ? nullptr
                               : document.value().graph.find_node(request.replace_node_id);
    if (!request.replace_node_id.empty()) {
        if (!request.expected_revision.has_value() ||
            *request.expected_revision != document.value().revision) {
            return Result<GraphMutationResult>::Error(app_status(
                ErrorCode::kInvalidArgument,
                "plugin reference update requires the current asset revision", "expected_revision",
                "Reload the parent asset and explicitly retry this call-site update."));
        }
        if (previous == nullptr)
            return Result<GraphMutationResult>::Error(
                app_status(ErrorCode::kInvalidArgument, "parent call site does not exist",
                           "node_id", "Select an existing parent call site."));
    }
    blueprint::Node node;
    node.id = unique_node_id(document.value().graph, templ_it->manifest_node_id);
    node.manifest_node_id = templ_it->manifest_node_id;
    node.display_name = templ_it->display_name;
    node.plugin_id = templ_it->plugin_id;
    node.plugin_version = templ_it->plugin_version;
    node.abi_version = templ_it->abi_version;
    node.contract_version = 1;
    node.activation_mode = blueprint::node_activation_mode_from_string(templ_it->activation_mode);
    if (!templ_it->language_node_kind.empty()) {
        node.language.kind =
            blueprint::language_node_kind_from_string(templ_it->language_node_kind);
        if (node.language.kind == blueprint::LanguageNodeKind::kInterfaceCall ||
            node.language.kind == blueprint::LanguageNodeKind::kEventEmit) {
            node.language.interface_asset_id = templ_it->target_asset_id;
            node.language.method_id = templ_it->interface_method_id;
        } else {
            node.language.target_asset_id = templ_it->target_asset_id;
        }
    }
    if (!templ_it->flow_node_kind.empty()) {
        node.control.kind = blueprint::control_node_kind_from_string(templ_it->flow_node_kind);
        if (node.control.kind == blueprint::ControlNodeKind::kIf) {
            node.control.condition_pin_id = "condition";
        } else if (node.control.kind == blueprint::ControlNodeKind::kForEach) {
            node.control.parameter_pin_id = "items";
            node.control.body_entry_pin_id = "body";
            node.control.max_iterations = 1000;
            node.control.max_elapsed_ms = 60000;
        } else if (node.control.kind == blueprint::ControlNodeKind::kWhile) {
            node.control.condition_pin_id = "condition";
            node.control.body_entry_pin_id = "body";
            node.control.max_iterations = 1000;
            node.control.max_elapsed_ms = 60000;
        }
    }
    node.metadata.position_x = request.position_x;
    node.metadata.position_y = request.position_y;
    if (previous != nullptr) {
        node.id = previous->id;
        node.metadata = previous->metadata;
    }
    Json default_payload = Json::object();
    for (const auto& socket : templ_it->sockets) {
        auto& pins = socket.direction == SocketDirection::kInput ? node.inputs : node.outputs;
        if (socket.socket_kind != "parameter" &&
            std::none_of(pins.begin(), pins.end(),
                         [&](const auto& pin) { return pin.id == socket.pin_id; })) {
            auto pin = graph_pin(socket.pin_id,
                                 socket.direction == SocketDirection::kInput
                                     ? blueprint::PinDirection::kInput
                                     : blueprint::PinDirection::kOutput,
                                 socket.schema_id, socket.type_id,
                                 socket.socket_kind == "exec" ? blueprint::PinKind::kExec
                                                              : blueprint::PinKind::kData);
            if (socket.socket_kind == "exec" && !socket.outcome_id.empty()) {
                pin.exec.outcome_id = socket.outcome_id;
                pin.exec.outcome_class =
                    blueprint::exec_outcome_class_from_string(socket.outcome_class);
                pin.exec.terminal_allowed = socket.terminal_allowed;
            }
            pins.push_back(std::move(pin));
        }
        if (socket.direction == SocketDirection::kInput && socket.default_data.has_value()) {
            auto default_status =
                write_json_path(default_payload, socket.path, socket.default_data.value());
            if (!default_status.ok()) {
                return Result<GraphMutationResult>::Error(std::move(default_status));
            }
        }
    }

    std::size_t affected_bindings = 0;
    if (previous != nullptr) {
        // Existing wires retain their identities and bindings. An incompatible interface
        // must be explicitly reconnected instead of losing edges during an update.
        for (const auto& edge : document.value().graph.edges) {
            const bool source = edge.from_node_id == previous->id;
            const bool target = edge.to_node_id == previous->id;
            if (!source && !target) continue;
            const auto& pin_id = source ? edge.from_pin_id : edge.to_pin_id;
            const auto& old_pins = source ? previous->outputs : previous->inputs;
            const auto& new_pins = source ? node.outputs : node.inputs;
            const auto old_pin = std::find_if(old_pins.begin(), old_pins.end(),
                                              [&](const auto& pin) { return pin.id == pin_id; });
            const auto new_pin = std::find_if(new_pins.begin(), new_pins.end(),
                                              [&](const auto& pin) { return pin.id == pin_id; });
            if (old_pin == old_pins.end() || new_pin == new_pins.end() ||
                old_pin->kind != new_pin->kind || old_pin->direction != new_pin->direction ||
                old_pin->schema_id != new_pin->schema_id || old_pin->type_id != new_pin->type_id ||
                old_pin->exec != new_pin->exec) {
                return Result<GraphMutationResult>::Error(app_status(
                    ErrorCode::kInvalidArgument,
                    "updated plugin interface is incompatible with connected pin " + pin_id,
                    "edges." + edge.id,
                    "Review this call site and reconnect the changed public interface."));
            }
            affected_bindings += std::max(std::size_t{1}, edge.field_bindings.size());
        }
    }
    GraphPatch patch;
    patch.expected_revision = document.value().revision;
    GraphPatchOperation operation;
    operation.kind = previous ? GraphPatchKind::kUpdateNode : GraphPatchKind::kAddNode;
    operation.node = node;
    patch.operations.push_back(std::move(operation));
    if (previous == nullptr && !default_payload.empty()) {
        GraphPatchOperation payload_operation;
        payload_operation.kind = GraphPatchKind::kSetNodePayloadJson;
        payload_operation.node_id = node.id;
        payload_operation.payload = default_payload;
        patch.operations.push_back(std::move(payload_operation));
    }
    const auto status = apply_graph_patch(session_edit, patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    GraphMutationResult result;
    if (previous)
        result.updated_node_id = node.id;
    else
        result.created_node_id = node.id;
    result.affected_binding_count = affected_bindings;
    result.graph = session_edit.document.graph;
    result.session = session_edit.summary;
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> GraphEditor::create_flow_node(const CreateFlowNodeRequest& request) {
    if (request.kind == blueprint::ControlNodeKind::kNone ||
        request.kind == blueprint::ControlNodeKind::kUnknown ||
        request.kind == blueprint::ControlNodeKind::kSubWorkflow ||
        request.kind == blueprint::ControlNodeKind::kOptimizer) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "unsupported Framework flow node kind", "kind",
            "Use Entry, Branch, Sequence, ForEach, While, Continue, Break, Phi, or Return."));
    }
    auto edit = sessions.begin_edit(request.session_id);
    if (edit.is_error()) return Result<GraphMutationResult>::Error(edit.status());
    auto document = Result<blueprint::BlueprintDocument>::Ok(edit.value().document);
    if (document.value().graph.execution_model != blueprint::GraphExecutionModel::kHybridToken) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument,
                       "flow nodes require an explicitly selected hybrid_token execution model",
                       "execution_model",
                       "Switch the Blueprint to hybrid_token before adding Framework flow nodes."));
    }
    auto templates = list_blueprint_node_templates();
    if (!templates.ok()) return Result<GraphMutationResult>::Error(templates.status());
    const auto kind_text = std::string(blueprint::to_string(request.kind));
    const auto found =
        std::find_if(templates.value().begin(), templates.value().end(), [&](const auto& item) {
            return item.category == "flow" && item.flow_node_kind == kind_text;
        });
    if (found == templates.value().end()) {
        return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kPluginNotFound, "Framework flow node template is unavailable",
                       "kind", "Rebuild the Core flow template catalog."));
    }
    return create_node_from_template(
        CreateNodeFromTemplateRequest{request.session_id, found->node_template_id,
                                      request.position_x, request.position_y},
        edit.value());
}

}  // namespace openocean::app::engine
