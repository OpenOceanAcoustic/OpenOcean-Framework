#include "host_internal.hpp"

namespace openocean::app_host {

std::optional<Json> graph_commands(openocean::app::OpenOceanEngine& engine,
                                   const fs::path& workspace_root, const Json& command) {
    const auto name = command.value("command", std::string{});
    if (name == "apply_blueprint_transaction") {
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

    if (name == "bind_session_to_asset") {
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

    if (name == "load_installed_sample") {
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
        auto current = engine.export_blueprint_document_json(session_id);
        if (current.is_error()) return command_failure(name, current.status());
        const auto current_json = Json::parse(current.value(), nullptr, false);
        if (!current_json.is_object() || !current_json.contains("revision") ||
            !current_json["revision"].is_number_unsigned()) {
            return command_failure(
                name,
                host_status(openocean::ErrorCode::kCacheCorrupt,
                            "session Blueprint revision is invalid", "session.blueprint.revision",
                            "Recreate the session before loading a sample."));
        }
        auto document = openocean::blueprint::BlueprintDocument::from_json(
            sample.value().blueprint_document_json);
        if (document.is_error()) return command_failure(name, document.status());
        if (node_id != document.value().node_payloads.begin()->first) {
            auto payload = std::move(document.value().node_payloads.begin()->second);
            document.value().node_payloads.clear();
            document.value().node_payloads[node_id] = std::move(payload);
        }
        document.value().revision = current_json["revision"].get<std::uint64_t>() + 1U;
        auto status = document.value().refresh_content_digest();
        if (!status.ok()) return command_failure(name, status);
        status = engine.set_blueprint_document_json(session_id, document.value().to_json());
        if (!status.ok()) return command_failure(name, status);

        auto out = command_success(name);
        out["plugin_id"] = plugin_id;
        out["plugin_version"] = plugin_version;
        out["session_id"] = session_id;
        out["node_id"] = node_id;
        out["payload_bytes"] = sample.value().payload_json.size();
        return out;
    }

    if (name == "set_graph_json") {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto graph_json = json_text_value(command, "graph_json");
        if (graph_json.empty()) {
            const auto graph_path = resolve_path(workspace_root, command, "graph_path");
            if (graph_path.empty())
                return command_failure(name, command_field_missing(name, "graph_json"));
            auto text = read_text_limited(graph_path, "commands[].graph_path");
            if (text.is_error()) return command_failure(name, text.status());
            graph_json = std::move(text).value();
        }
        auto status = engine.set_graph_json(session_id, graph_json);
        if (!status.ok()) return command_failure(name, status);
        return command_success(name);
    }

    if (name == "export_graph_json") {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto exported = engine.export_graph_json(session_id);
        if (exported.is_error()) return command_failure(name, exported.status());
        auto out = command_success(name);
        out["session_id"] = session_id;
        out["graph_json"] = exported.value();
        const auto graph_path = resolve_path(workspace_root, command, "graph_path");
        if (!graph_path.empty()) {
            auto status = write_text(graph_path, exported.value());
            if (!status.ok()) return command_failure(name, status);
            out["graph_path"] = graph_path.string();
        }
        return out;
    }

    if (name == "set_blueprint_document_json") {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto document_json = json_text_value(command, "blueprint_document_json");
        if (document_json.empty()) {
            const auto document_path = resolve_path(workspace_root, command, "document_path");
            if (document_path.empty()) {
                return command_failure(name,
                                       command_field_missing(name, "blueprint_document_json"));
            }
            auto text = read_text_limited(document_path, "commands[].document_path");
            if (text.is_error()) return command_failure(name, text.status());
            document_json = std::move(text).value();
        }
        auto status = engine.set_blueprint_document_json(session_id, document_json);
        if (!status.ok()) return command_failure(name, status);
        return command_success(name);
    }

    if (name == "export_blueprint_document_json") {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto exported = engine.export_blueprint_document_json(session_id);
        if (exported.is_error()) return command_failure(name, exported.status());
        auto out = command_success(name);
        out["session_id"] = session_id;
        out["blueprint_document_json"] = exported.value();
        const auto document_path = resolve_path(workspace_root, command, "document_path");
        if (!document_path.empty()) {
            auto status = write_text(document_path, exported.value());
            if (!status.ok()) return command_failure(name, status);
            out["document_path"] = document_path.string();
        }
        return out;
    }

    if (name == "apply_graph_patch") {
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

    if (name == "list_blueprint_node_templates") {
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

    if (name == "create_value_control_for_socket") {
        openocean::app::CreateValueControlRequest request;
        request.session_id = command.value("session_id", std::string{});
        request.target_node_id = command.value("target_node_id", std::string{});
        request.target_pin_id = command.value("target_pin_id", std::string{});
        request.target_field = command.value("target_field", std::string{});
        const auto control_kind = openocean::app::socket_value_kind_from_string(
            command.value("control_kind", std::string{"auto"}));
        if (!control_kind.ok()) return command_failure(name, control_kind.status());
        request.control_kind = control_kind.value();
        if (command.contains("value")) request.value_json = json_text_value(command, "value");
        auto mutation = engine.create_value_control_for_socket(request);
        if (mutation.is_error()) return command_failure(name, mutation.status());
        auto out = command_success(name);
        out["mutation"] = graph_mutation_json(mutation.value());
        return out;
    }

    if (name == "create_sink_for_socket") {
        openocean::app::CreateSocketSinkRequest request;
        request.session_id = command.value("session_id", std::string{});
        request.source_node_id = command.value("source_node_id", std::string{});
        request.source_pin_id = command.value("source_pin_id", std::string{});
        request.source_field = command.value("source_field", std::string{});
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

    if (name == "validate_graph") {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto result = engine.validate_graph(session_id);
        auto out = command_success(name);
        out["result"] = runner_result_json(result);
        out["validation_ok"] = result.ok();
        return out;
    }

    if (name == "set_graph_execution_model") {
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
        auto document = engine.export_blueprint_document_json(session_id);
        if (document.ok()) out["blueprint_document_json"] = document.value();
        return out;
    }

    if (name == "recommend_adapters") {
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

    if (name == "create_node_from_template" || name == "update_node_plugin_reference") {
        openocean::app::CreateNodeFromTemplateRequest request;
        request.session_id = command.value("session_id", std::string{});
        request.template_id = command.value("template_id", std::string{});
        request.position_x = command.value("position_x", 0.0);
        request.position_y = command.value("position_y", 0.0);
        if (name == "update_node_plugin_reference") {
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

    if (name == "create_flow_node") {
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

    if (name == "connect_blueprint_sockets") {
        openocean::app::ConnectBlueprintSocketsRequest request;
        request.session_id = command.value("session_id", std::string{});
        request.source_node_id = command.value("source_node_id", std::string{});
        request.source_pin_id = command.value("source_pin_id", std::string{});
        request.source_field = command.value("source_field", std::string{});
        request.target_node_id = command.value("target_node_id", std::string{});
        request.target_pin_id = command.value("target_pin_id", std::string{});
        request.target_field = command.value("target_field", std::string{});
        auto mutation = engine.connect_blueprint_sockets(request);
        if (mutation.is_error()) return command_failure(name, mutation.status());
        auto out = command_success(name);
        out["mutation"] = graph_mutation_json(mutation.value());
        return out;
    }

    if (name == "connect_exec_sockets") {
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

    if (name == "connect_compatible_fields") {
        openocean::app::ConnectCompatibleFieldsRequest request;
        request.session_id = command.value("session_id", std::string{});
        request.source_node_id = command.value("source_node_id", std::string{});
        request.target_node_id = command.value("target_node_id", std::string{});
        if (command.contains("expected_revision") && !command.at("expected_revision").is_null())
            request.expected_revision = command.at("expected_revision").get<std::uint64_t>();
        for (const auto& choice : command.value("selected_connections", Json::array())) {
            request.selected_connections.push_back({choice.at("source_pin_id").get<std::string>(),
                                                    choice.value("source_field", std::string{}),
                                                    choice.at("target_pin_id").get<std::string>(),
                                                    choice.value("target_field", std::string{}),
                                                    ""});
        }
        auto mutation = engine.connect_compatible_fields(request);
        if (mutation.is_error()) return command_failure(name, mutation.status());
        auto out = command_success(name);
        out["mutation"] = graph_mutation_json(mutation.value());
        return out;
    }

    if (name == "update_node_field_value") {
        openocean::app::UpdateNodeFieldValueRequest request;
        request.session_id = command.value("session_id", std::string{});
        request.node_id = command.value("node_id", std::string{});
        request.pin_id = command.value("pin_id", std::string{});
        request.field_path = command.value("field_path", std::string{});
        if (command.contains("value")) request.value_json = command.at("value").dump();
        auto mutation = engine.update_node_field_value(request);
        if (mutation.is_error()) return command_failure(name, mutation.status());
        auto out = command_success(name);
        out["mutation"] = graph_mutation_json(mutation.value());
        return out;
    }

    if (name == "remove_blueprint_connection") {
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
