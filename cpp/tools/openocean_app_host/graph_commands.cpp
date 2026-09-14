#include "host_internal.hpp"

namespace openocean::app_host {

std::optional<Json> graph_commands(openocean::app::OpenOceanEngine& engine,
                                   const fs::path& workspace_root, const Json& command,
                                   CommandKind command_kind) {
    const auto name = command.value("command", std::string{});
    if (command_kind == CommandKind::kApplyBlueprintTransaction) {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        auto transaction = parse_blueprint_transaction(command);
        if (transaction.is_error()) return command_failure(name, transaction.status());
        auto result =
            engine.apply_blueprint_transaction(project_id, std::move(transaction).value());
        if (result.is_error()) return command_failure(name, result.status());
        auto out = command_success(name);
        out["transaction"] = transaction_result_json(result.value());
        return out;
    }

    if (command_kind == CommandKind::kBindSessionToAsset) {
        const auto session_id = command.value("session_id", std::string{});
        const auto project_id = command.value("project_id", std::string{});
        auto asset_id =
            openocean::project::AssetId::parse(command.value("asset_id", std::string{}));
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        if (asset_id.is_error()) return command_failure(name, asset_id.status());
        auto status = engine.bind_session_to_asset(session_id, project_id, asset_id.value());
        return status.ok() ? std::optional<Json>(command_success(name))
                           : std::optional<Json>(command_failure(name, status));
    }

    if (command_kind == CommandKind::kLoadInstalledSample) {
        const auto session_id = command.value("session_id", std::string{});
        const auto plugin_id = command.value("plugin_id", std::string{});
        const auto plugin_version = command.value("plugin_version", std::string{});
        const auto node_id = command.value("node_id", std::string{"sample_node"});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        if (plugin_id.empty())
            return command_failure(name, command_field_missing(name, "plugin_id"));

        auto sample = engine.load_installed_sample(plugin_id, plugin_version);
        if (sample.is_error()) return command_failure(name, sample.status());
        auto current = engine.export_blueprint_document(session_id);
        if (current.is_error()) return command_failure(name, current.status());
        auto document = Result<blueprint::BlueprintDocument>::Ok(sample.value().document);
        if (node_id != document.value().node_payloads.begin()->first) {
            auto payload = std::move(document.value().node_payloads.begin()->second);
            document.value().node_payloads.clear();
            document.value().node_payloads[node_id] = std::move(payload);
        }
        document.value().revision = current.value().revision + 1U;
        auto status = document.value().refresh_content_digest();
        if (!status.ok()) return command_failure(name, status);
        status = engine.set_blueprint_document(session_id, std::move(document).value());
        if (!status.ok()) return command_failure(name, status);

        auto out = command_success(name);
        out["plugin_id"] = plugin_id;
        out["plugin_version"] = plugin_version;
        out["session_id"] = session_id;
        out["node_id"] = node_id;
        out["payload_bytes"] = sample.value().payload.dump().size();
        return out;
    }

    if (command_kind == CommandKind::kSetGraphJson) {
        const auto session_id = command.value("session_id", std::string{});
        auto object = structured_field(command, "graph", "graph_json");
        if (!object.ok() && !command.contains("graph") && !command.contains("graph_json")) {
            const auto path = resolve_path(workspace_root, command, "graph_path");
            auto text = read_text_limited(path, "graph_path");
            if (!text.ok()) return command_failure(name, text.status());
            object = structured_field(Json{{"graph_json", text.value()}}, "graph", "graph_json");
        }
        if (!object.ok()) return command_failure(name, object.status());
        auto request = blueprint::Graph::from_json_value(object.value());
        if (!request.ok()) return command_failure(name, request.status());
        auto status = engine.set_graph(session_id, std::move(request).value());
        return status.ok() ? command_success(name) : command_failure(name, status);
    }

    if (command_kind == CommandKind::kExportGraphJson) {
        const auto session_id = command.value("session_id", std::string{});
        auto exported = engine.export_graph(session_id);
        if (!exported.ok()) return command_failure(name, exported.status());
        auto out = command_success(name);
        out["session_id"] = session_id;
        out["graph"] = exported.value().to_json_value();
        out["graph_json"] = exported.value().to_json();  // Legacy response DTO only.
        const auto path = resolve_path(workspace_root, command, "graph_path");
        if (!path.empty()) {
            const auto status = write_text(path, exported.value().to_json());
            if (!status.ok()) return command_failure(name, status);
        }
        return out;
    }

    if (command_kind == CommandKind::kSetBlueprintDocumentJson) {
        const auto session_id = command.value("session_id", std::string{});
        auto object = structured_field(command, "blueprint_document", "blueprint_document_json");
        if (!object.ok() && !command.contains("blueprint_document") &&
            !command.contains("blueprint_document_json")) {
            const auto path = resolve_path(workspace_root, command, "document_path");
            auto text = read_text_limited(path, "document_path");
            if (!text.ok()) return command_failure(name, text.status());
            object = structured_field(Json{{"blueprint_document_json", text.value()}},
                                      "blueprint_document", "blueprint_document_json");
        }
        if (!object.ok()) return command_failure(name, object.status());
        auto request = blueprint::BlueprintDocument::from_json_value(object.value());
        if (!request.ok()) return command_failure(name, request.status());
        auto status = engine.set_blueprint_document(session_id, std::move(request).value());
        return status.ok() ? command_success(name) : command_failure(name, status);
    }

    if (command_kind == CommandKind::kExportBlueprintDocumentJson) {
        const auto session_id = command.value("session_id", std::string{});
        auto exported = engine.export_blueprint_document(session_id);
        if (!exported.ok()) return command_failure(name, exported.status());
        auto out = command_success(name);
        out["session_id"] = session_id;
        out["blueprint_document"] = exported.value().to_json_value();
        out["blueprint_document_json"] = exported.value().to_json();  // Legacy response DTO only.
        const auto path = resolve_path(workspace_root, command, "document_path");
        if (!path.empty()) {
            const auto status = write_text(path, exported.value().to_json());
            if (!status.ok()) return command_failure(name, status);
        }
        return out;
    }

    if (command_kind == CommandKind::kApplyGraphPatch) {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto patch = parse_graph_patch(command);
        if (patch.is_error()) return command_failure(name, patch.status());
        auto status = engine.apply_graph_patch(session_id, patch.value());
        if (!status.ok()) return command_failure(name, status);
        auto out = command_success(name);
        out["operation_count"] = patch.value().operations.size();
        return out;
    }

    if (command_kind == CommandKind::kListBlueprintNodeTemplates) {
        const auto project_id = command.value("project_id", std::string{});
        auto templates = project_id.empty() ? engine.list_blueprint_node_templates()
                                            : engine.list_blueprint_node_templates(project_id);
        if (templates.is_error()) return command_failure(name, templates.status());
        auto out = command_success(name);
        out["templates"] = Json::array();
        for (const auto& templ : templates.value()) {
            out["templates"].push_back(node_template_json(templ));
        }
        out["template_count"] = templates.value().size();
        return out;
    }

    if (command_kind == CommandKind::kCreateValueControlForSocket) {
        openocean::app::CreateValueControlRequest request;
        request.session_id = command.value("session_id", std::string{});
        request.target_node_id = command.value("target_node_id", std::string{});
        request.target_pin_id = command.value("target_pin_id", std::string{});
        auto target_path = field_path_value(command, "target_path", "target_field");
        if (!target_path.ok()) return command_failure(name, target_path.status());
        request.target_path = std::move(target_path).value();
        const auto control_kind = openocean::app::socket_value_kind_from_string(
            command.value("control_kind", std::string{"auto"}));
        if (!control_kind.ok()) return command_failure(name, control_kind.status());
        request.control_kind = control_kind.value();
        if (command.contains("value")) request.value = command.at("value");
        auto mutation = engine.create_value_control_for_socket(request);
        if (mutation.is_error()) return command_failure(name, mutation.status());
        auto out = command_success(name);
        out["mutation"] = graph_mutation_json(mutation.value());
        return out;
    }

    if (command_kind == CommandKind::kCreateSinkForSocket) {
        openocean::app::CreateSocketSinkRequest request;
        request.session_id = command.value("session_id", std::string{});
        request.source_node_id = command.value("source_node_id", std::string{});
        request.source_pin_id = command.value("source_pin_id", std::string{});
        auto source_path = field_path_value(command, "source_path", "source_field");
        if (!source_path.ok()) return command_failure(name, source_path.status());
        request.source_path = std::move(source_path).value();
        const auto sink_kind = openocean::app::socket_sink_kind_from_string(
            command.value("sink_kind", std::string{"save_json"}));
        if (!sink_kind.ok()) return command_failure(name, sink_kind.status());
        request.sink_kind = sink_kind.value();
        if (command.contains("path") && !command.at("path").is_string())
            return command_failure(
                name, host_status(openocean::ErrorCode::kTypeMismatch, "sink path must be a string",
                                  "path", "Provide a relative output path."));
        if (command.contains("path") && command.at("path").is_string()) {
            request.path = command.at("path").get<std::string>();
        }
        auto mutation = engine.create_sink_for_socket(request);
        if (mutation.is_error()) return command_failure(name, mutation.status());
        auto out = command_success(name);
        out["mutation"] = graph_mutation_json(mutation.value());
        return out;
    }

    if (command_kind == CommandKind::kValidateGraph) {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto result = engine.validate_graph(session_id);
        auto out = command_success(name);
        out["result"] = runner_result_json(result);
        out["validation_ok"] = result.ok();
        return out;
    }

    if (command_kind == CommandKind::kSetGraphExecutionModel) {
        const auto session_id = command.value("session_id", std::string{});
        const auto model_text = command.value("execution_model", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        if (model_text != "dataflow" && model_text != "hybrid_token") {
            return command_failure(
                name, host_status(openocean::ErrorCode::kInvalidArgument,
                                  "execution_model must be dataflow or hybrid_token",
                                  "execution_model", "Select one explicit graph execution model."));
        }
        std::optional<std::uint64_t> expected_revision;
        if (command.contains("expected_revision")) {
            expected_revision = command.at("expected_revision").get<std::uint64_t>();
        }
        const auto status = engine.set_graph_execution_model(
            session_id, openocean::blueprint::graph_execution_model_from_string(model_text),
            expected_revision);
        if (!status.ok()) return command_failure(name, status);
        auto out = command_success(name);
        auto document = engine.export_blueprint_document(session_id);
        if (document.ok()) {
            out["blueprint_document"] = document.value().to_json_value();
            out["blueprint_document_json"] = document.value().to_json();
        }
        return out;
    }

    if (command_kind == CommandKind::kRecommendAdapters) {
        auto recommendations =
            engine.recommend_adapters(command.value("source_schema_id", std::string{}),
                                      command.value("target_schema_id", std::string{}));
        if (recommendations.is_error()) {
            return command_failure(name, recommendations.status());
        }
        auto out = command_success(name);
        out["recommendations"] = Json::array();
        for (const auto& item : recommendations.value()) {
            out["recommendations"].push_back(adapter_recommendation_json(item));
        }
        out["recommendation_count"] = recommendations.value().size();
        return out;
    }

    if (command_kind == CommandKind::kCreateNodeFromTemplate ||
        command_kind == CommandKind::kUpdateNodePluginReference) {
        openocean::app::CreateNodeFromTemplateRequest request;
        request.session_id = command.value("session_id", std::string{});
        request.template_id = command.value("template_id", std::string{});
        request.position_x = command.value("position_x", 0.0);
        request.position_y = command.value("position_y", 0.0);
        if (command_kind == CommandKind::kUpdateNodePluginReference) {
            request.replace_node_id = command.value("node_id", std::string{});
            if (command.contains("expected_revision"))
                request.expected_revision = command.at("expected_revision").get<std::uint64_t>();
            if (request.replace_node_id.empty())
                return command_failure(
                    name, host_status(openocean::ErrorCode::kFieldMissing, "node_id is required",
                                      "node_id", "Select a parent call site."));
        }
        auto mutation = engine.create_node_from_template(request);
        if (mutation.is_error()) return command_failure(name, mutation.status());
        auto out = command_success(name);
        out["mutation"] = graph_mutation_json(mutation.value());
        return out;
    }

    if (command_kind == CommandKind::kCreateFlowNode) {
        openocean::app::CreateFlowNodeRequest request;
        request.session_id = command.value("session_id", std::string{});
        request.kind = openocean::blueprint::control_node_kind_from_string(
            command.value("kind", std::string{}));
        request.position_x = command.value("position_x", 0.0);
        request.position_y = command.value("position_y", 0.0);
        auto mutation = engine.create_flow_node(request);
        if (mutation.is_error()) return command_failure(name, mutation.status());
        auto out = command_success(name);
        out["mutation"] = graph_mutation_json(mutation.value());
        return out;
    }

    if (command_kind == CommandKind::kConnectBlueprintSockets) {
        openocean::app::ConnectBlueprintSocketsRequest request;
        request.session_id = command.value("session_id", std::string{});
        request.source_node_id = command.value("source_node_id", std::string{});
        request.source_pin_id = command.value("source_pin_id", std::string{});
        auto source_path = field_path_value(command, "source_path", "source_field");
        if (!source_path.ok()) return command_failure(name, source_path.status());
        request.source_path = std::move(source_path).value();
        request.target_node_id = command.value("target_node_id", std::string{});
        request.target_pin_id = command.value("target_pin_id", std::string{});
        auto target_path = field_path_value(command, "target_path", "target_field");
        if (!target_path.ok()) return command_failure(name, target_path.status());
        request.target_path = std::move(target_path).value();
        auto mutation = engine.connect_blueprint_sockets(request);
        if (mutation.is_error()) return command_failure(name, mutation.status());
        auto out = command_success(name);
        out["mutation"] = graph_mutation_json(mutation.value());
        return out;
    }

    if (command_kind == CommandKind::kConnectExecSockets) {
        openocean::app::ConnectExecSocketsRequest request;
        request.session_id = command.value("session_id", std::string{});
        request.source_node_id = command.value("source_node_id", std::string{});
        request.source_pin_id = command.value("source_pin_id", std::string{});
        request.target_node_id = command.value("target_node_id", std::string{});
        request.target_pin_id = command.value("target_pin_id", std::string{});
        auto mutation = engine.connect_exec_sockets(request);
        if (mutation.is_error()) return command_failure(name, mutation.status());
        auto out = command_success(name);
        out["mutation"] = graph_mutation_json(mutation.value());
        return out;
    }

    if (command_kind == CommandKind::kConnectCompatibleFields) {
        openocean::app::ConnectCompatibleFieldsRequest request;
        request.session_id = command.value("session_id", std::string{});
        request.source_node_id = command.value("source_node_id", std::string{});
        request.target_node_id = command.value("target_node_id", std::string{});
        if (command.contains("expected_revision") && !command.at("expected_revision").is_null())
            request.expected_revision = command.at("expected_revision").get<std::uint64_t>();
        for (const auto& choice : command.value("selected_connections", Json::array())) {
            auto source = field_path_value(choice, "source_path", "source_field");
            auto target = field_path_value(choice, "target_path", "target_field");
            if (!source.ok()) return command_failure(name, source.status());
            if (!target.ok()) return command_failure(name, target.status());
            app::ConnectionCandidate candidate;
            candidate.source_pin_id = choice.at("source_pin_id").get<std::string>();
            candidate.target_pin_id = choice.at("target_pin_id").get<std::string>();
            candidate.source_path = source.value();
            candidate.target_path = target.value();
            request.selected_connections.push_back(std::move(candidate));
        }
        auto mutation = engine.connect_compatible_fields(request);
        if (mutation.is_error()) return command_failure(name, mutation.status());
        auto out = command_success(name);
        out["mutation"] = graph_mutation_json(mutation.value());
        return out;
    }

    if (command_kind == CommandKind::kUpdateNodeFieldValue) {
        openocean::app::UpdateNodeFieldValueRequest request;
        request.session_id = command.value("session_id", std::string{});
        request.node_id = command.value("node_id", std::string{});
        request.pin_id = command.value("pin_id", std::string{});
        auto path = field_path_value(command, "path", "field_path");
        if (!path.ok()) return command_failure(name, path.status());
        request.path = std::move(path).value();
        if (command.contains("value")) request.value = command.at("value");
        auto mutation = engine.update_node_field_value(request);
        if (mutation.is_error()) return command_failure(name, mutation.status());
        auto out = command_success(name);
        out["mutation"] = graph_mutation_json(mutation.value());
        return out;
    }

    if (command_kind == CommandKind::kRemoveBlueprintConnection) {
        const auto session_id = command.value("session_id", std::string{});
        const auto edge_id = command.value("edge_id", std::string{});
        auto mutation = engine.remove_blueprint_connection(session_id, edge_id);
        if (mutation.is_error()) return command_failure(name, mutation.status());
        auto out = command_success(name);
        out["mutation"] = graph_mutation_json(mutation.value());
        return out;
    }
    return std::nullopt;
}

}  // namespace openocean::app_host
