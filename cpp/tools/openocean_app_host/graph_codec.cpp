#include "host_internal.hpp"

namespace openocean::app_host {

[[nodiscard]] Json control_command_json(
    const openocean::app::AppControlCommandDescriptor& command) {
    return Json{
        {"name", command.name},
        {"category", command.category},
        {"required_fields", command.required_fields},
        {"purpose", command.purpose},
        {"scenario_safe", command.scenario_safe},
        {"interactive_safe", command.interactive_safe},
        {"mutates_graph", command.mutates_graph},
        {"controls_run", command.controls_run},
        {"mutates_project", command.mutates_project},
        {"requires_write_lock", command.requires_write_lock},
    };
}

[[nodiscard]] openocean::Result<openocean::app::GraphPatch> parse_graph_patch(const Json& command) {
    if (!command.contains("operations") || !command.at("operations").is_array()) {
        return openocean::Result<openocean::app::GraphPatch>::Error(host_status(
            openocean::ErrorCode::kFieldMissing, "apply_graph_patch requires operations array",
            "commands[].operations", "Provide at least one graph patch operation."));
    }

    openocean::app::GraphPatch patch;
    if (auto revision = command.find("expected_revision"); revision != command.end()) {
        if (!revision->is_number_unsigned()) {
            return openocean::Result<openocean::app::GraphPatch>::Error(
                host_status(openocean::ErrorCode::kTypeMismatch,
                            "graph patch expected_revision must be an unsigned integer",
                            "commands[].expected_revision",
                            "Use the revision returned by the last Blueprint document export."));
        }
        patch.expected_revision = revision->get<std::uint64_t>();
    }
    for (const auto& item : command.at("operations")) {
        if (!item.is_object()) {
            return openocean::Result<openocean::app::GraphPatch>::Error(host_status(
                openocean::ErrorCode::kTypeMismatch, "graph patch operation must be an object",
                "commands[].operations[]", "Use object patch commands."));
        }

        const auto kind = item.value("kind", std::string{});
        openocean::app::GraphPatchOperation op;
        if (kind == "add_node" || kind == "update_node") {
            if (!item.contains("node") || !item.at("node").is_object()) {
                return openocean::Result<openocean::app::GraphPatch>::Error(host_status(
                    openocean::ErrorCode::kFieldMissing, "node patch requires node object",
                    "commands[].operations[].node", "Provide a serialized Blueprint node."));
            }
            op.kind = kind == "add_node" ? openocean::app::GraphPatchKind::kAddNode
                                         : openocean::app::GraphPatchKind::kUpdateNode;
            openocean::blueprint::from_json(item.at("node"), op.node);
        } else if (kind == "remove_node") {
            op.kind = openocean::app::GraphPatchKind::kRemoveNode;
            op.node_id = item.value("node_id", std::string{});
        } else if (kind == "add_edge") {
            if (!item.contains("edge") || !item.at("edge").is_object()) {
                return openocean::Result<openocean::app::GraphPatch>::Error(host_status(
                    openocean::ErrorCode::kFieldMissing, "add_edge requires edge object",
                    "commands[].operations[].edge", "Provide a serialized Blueprint edge."));
            }
            op.kind = openocean::app::GraphPatchKind::kAddEdge;
            openocean::blueprint::from_json(item.at("edge"), op.edge);
        } else if (kind == "remove_edge") {
            op.kind = openocean::app::GraphPatchKind::kRemoveEdge;
            op.edge_id = item.value("edge_id", std::string{});
        } else if (kind == "set_node_payload_json") {
            op.kind = openocean::app::GraphPatchKind::kSetNodePayloadJson;
            op.node_id = item.value("node_id", std::string{});
            auto payload = structured_field(item, "payload", "payload_json");
            if (!payload.ok()) return Result<app::GraphPatch>::Error(payload.status());
            op.payload = payload.value();
        } else if (kind == "set_node_metadata") {
            op.kind = openocean::app::GraphPatchKind::kSetNodeMetadata;
            op.node_id = item.value("node_id", std::string{});
            if (!item.contains("metadata") || !item.at("metadata").is_object()) {
                return openocean::Result<openocean::app::GraphPatch>::Error(
                    host_status(openocean::ErrorCode::kFieldMissing,
                                "set_node_metadata requires metadata object",
                                "commands[].operations[].metadata",
                                "Provide serialized node authoring metadata."));
            }
            openocean::blueprint::from_json(item.at("metadata"), op.node_metadata);
        } else if (kind == "set_edge_field_bindings") {
            op.kind = openocean::app::GraphPatchKind::kSetEdgeFieldBindings;
            op.edge_id = item.value("edge_id", std::string{});
            if (item.contains("field_bindings") && item.at("field_bindings").is_array()) {
                for (const auto& binding_json : item.at("field_bindings")) {
                    auto binding =
                        openocean::contracts::FieldBinding::from_json_value(binding_json);
                    if (binding.is_error()) {
                        return openocean::Result<openocean::app::GraphPatch>::Error(
                            binding.status());
                    }
                    op.field_bindings.push_back(std::move(binding).value());
                }
            }
        } else if (kind == "set_graph_metadata") {
            op.kind = openocean::app::GraphPatchKind::kSetGraphMetadata;
            if (item.contains("metadata") && item.at("metadata").is_object()) {
                openocean::blueprint::from_json(item.at("metadata"), op.metadata);
            }
        } else {
            return openocean::Result<openocean::app::GraphPatch>::Error(host_status(
                openocean::ErrorCode::kInvalidArgument, "unknown graph patch operation: " + kind,
                "commands[].operations[].kind", "Use a supported GraphPatchKind command."));
        }
        patch.operations.push_back(std::move(op));
    }
    return openocean::Result<openocean::app::GraphPatch>::Ok(std::move(patch));
}

[[nodiscard]] Json socket_json(const openocean::app::BlueprintSocketDescriptor& socket) {
    return Json{
        {"socket_id", socket.socket_id},
        {"node_template_id", socket.node_template_id},
        {"pin_id", socket.pin_id},
        {"field_path", socket.field_path},
        {"path", socket.path.to_json()},
        {"has_default", socket.default_data.has_value()},
        {"default_data", socket.default_data ? Json(*socket.default_data) : Json()},
        {"direction", std::string(openocean::app::to_string(socket.direction))},
        {"schema_id", socket.schema_id},
        {"type_id", socket.type_id},
        {"value_type", socket.value_type},
        {"min", socket.min ? Json(*socket.min) : Json(nullptr)},
        {"max", socket.max ? Json(*socket.max) : Json(nullptr)},
        {"unit", socket.unit},
        {"shape", socket.shape},
        {"semantic_tags", socket.semantic_tags},
        {"required", socket.required},
        {"widget", socket.widget},
        {"enum_values", socket.enum_values},
        {"default_value", socket.default_value},
        {"connectable", socket.connectable},
        {"group", socket.group},
        {"importance", socket.importance},
        {"display_name", socket.display_name},
        {"description", socket.description},
        {"socket_kind", socket.socket_kind},
        {"schema_version", socket.schema_version},
        {"role", socket.role},
        {"outcome_id", socket.outcome_id},
        {"outcome_class", socket.outcome_class},
        {"terminal_allowed", socket.terminal_allowed},
        {"default_route", socket.default_route},
    };
}

[[nodiscard]] Json control_contract_json() {
    Json commands = Json::array();
    for (const auto& descriptor : openocean::app::application_control_commands()) {
        commands.push_back(control_command_json(descriptor));
    }
    const auto build = openocean::product_build_facts();
    return Json{
        {"format", "openocean.app_host.control_contract"},
        {"capabilities", Json::array({"structured_documents.v1", "field_path_segments.v1"})},
        {"format_version", 1},
        {"contract_version", std::string(openocean::app::kApplicationControlContractVersion)},
        {"framework_version", build.product_version},
        {"source_commit", build.source_commit},
        {"build_type", build.build_type},
        {"target_arch", build.target_arch},
        {"transport", "ndjson_stdio"},
        {"framing", "one_utf8_json_object_per_line"},
        {"request_id_required", true},
        {"command_count", commands.size()},
        {"commands", std::move(commands)},
    };
}

[[nodiscard]] Json node_template_json(const openocean::app::BlueprintNodeTemplate& templ) {
    Json sockets = Json::array();
    for (const auto& socket : templ.sockets) {
        sockets.push_back(socket_json(socket));
    }
    return Json{
        {"node_template_id", templ.node_template_id},
        {"manifest_node_id", templ.manifest_node_id},
        {"display_name", templ.display_name},
        {"plugin_display_name", templ.plugin_display_name},
        {"plugin_id", templ.plugin_id},
        {"plugin_version", templ.plugin_version},
        {"abi_version", templ.abi_version},
        {"package_execution_kind", templ.package_execution_kind},
        {"category", templ.category},
        {"node_role", templ.node_role},
        {"activation_mode", templ.activation_mode},
        {"adapter_source_schema_id", templ.adapter_source_schema_id},
        {"adapter_target_schema_id", templ.adapter_target_schema_id},
        {"adapter_lossless", templ.adapter_lossless},
        {"adapter_deterministic", templ.adapter_deterministic},
        {"adapter_stateful", templ.adapter_stateful},
        {"adapter_streaming", templ.adapter_streaming},
        {"language_node_kind", templ.language_node_kind},
        {"flow_node_kind", templ.flow_node_kind},
        {"target_asset_id", templ.target_asset_id},
        {"interface_method_id", templ.interface_method_id},
        {"sockets", std::move(sockets)},
    };
}

[[nodiscard]] Json adapter_recommendation_json(const openocean::app::AdapterRecommendation& item) {
    return Json{{"node_template_id", item.node_template_id},
                {"plugin_id", item.plugin_id},
                {"plugin_version", item.plugin_version},
                {"manifest_node_id", item.manifest_node_id},
                {"display_name", item.display_name},
                {"source_schema_id", item.source_schema_id},
                {"target_schema_id", item.target_schema_id},
                {"lossless", item.lossless},
                {"deterministic", item.deterministic},
                {"stateful", item.stateful},
                {"streaming", item.streaming}};
}

[[nodiscard]] Json graph_mutation_json(const openocean::app::GraphMutationResult& result) {
    Json candidates = Json::array();
    for (const auto& candidate : result.connection_candidates) {
        candidates.push_back(
            {{"source_pin_id", candidate.source_pin_id},
             {"source_path",
              candidate.source_path ? candidate.source_path->to_json() : nlohmann::json::array()},
             {"target_pin_id", candidate.target_pin_id},
             {"target_path",
              candidate.target_path ? candidate.target_path->to_json() : nlohmann::json::array()},
             {"status", candidate.status}});
    }
    return Json{
        {"connection_candidates", std::move(candidates)},
        {"session", session_json(result.session)},
        {"created_node_id", result.created_node_id},
        {"updated_node_id", result.updated_node_id},
        {"created_edge_id", result.created_edge_id},
        {"affected_binding_count", result.affected_binding_count},
        {"graph", result.graph.to_json_value()},
        {"graph_json", result.graph.to_json()},
    };
}

}  // namespace openocean::app_host
