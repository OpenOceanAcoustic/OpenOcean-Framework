#include "host_internal.hpp"

namespace openocean::app_host {

std::optional<Json> session_commands(openocean::app::OpenOceanEngine& engine,
                                     const fs::path& workspace_root, const CommandRequest& command,
                                     CommandKind kind) {
    const auto name = command.value("command", std::string{});
    if (kind == CommandKind::kProbe) {
        auto out = command_success(name);
        out["host"] = "openocean_app_host";
        out["capabilities"] = Json::array({"structured_documents.v1", "field_path_segments.v1",
                                           "concurrent_commands.v1", "plugin_editor_description.v1",
                                           "independent_control.v1", "command_receipt_results.v1"});
        out["version"] = openocean::library_version().to_string();
        out["workspace_root"] = workspace_root.string();
        auto plugins = engine.list_plugins();
        out["packages"] = Json::array();
        if (plugins.ok()) {
            for (const auto& plugin : plugins.value()) {
                out["packages"].push_back(plugin_entry_json(plugin));
            }
            out["package_count"] = plugins.value().size();
        } else if (plugins.status().code() == openocean::ErrorCode::kFileNotFound) {
            out["package_count"] = 0;
            out["plugin_store_status"] = status_json(plugins.status());
        } else {
            return command_failure(name, plugins.status());
        }
        out["sessions"] = Json::array();
        for (const auto& session : engine.list_sessions()) {
            out["sessions"].push_back(session_json(session));
        }
        return out;
    }

    if (kind == CommandKind::kListControlCommands) {
        auto out = command_success(name);
        out["contract_version"] = std::string(openocean::app::kApplicationControlContractVersion);
        out["commands"] = Json::array();
        for (const auto& descriptor : openocean::app::application_control_commands()) {
            out["commands"].push_back(control_command_json(descriptor));
        }
        out["command_count"] = openocean::app::application_control_commands().size();
        return out;
    }

    if (kind == CommandKind::kCreateSession) {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto created = engine.create_session(session_id);
        if (created.is_error()) return command_failure(name, created.status());
        auto out = command_success(name);
        out["session"] = session_json(created.value());
        return out;
    }

    if (kind == CommandKind::kListSessions) {
        auto out = command_success(name);
        out["sessions"] = Json::array();
        for (const auto& session : engine.list_sessions()) {
            out["sessions"].push_back(session_json(session));
        }
        return out;
    }

    if (kind == CommandKind::kInstallPlugin) {
        const auto apkg = resolve_path(workspace_root, command, "apkg");
        if (apkg.empty()) return command_failure(name, command_field_missing(name, "apkg"));
        const auto mode_text = command.value("mode", std::string{"reject"});
        openocean::plugin::PluginInstallMode mode;
        if (mode_text == "reject") {
            mode = openocean::plugin::PluginInstallMode::kRejectExisting;
        } else if (mode_text == "replace") {
            mode = openocean::plugin::PluginInstallMode::kReplaceExisting;
        } else {
            return command_failure(name, host_status(openocean::ErrorCode::kInvalidArgument,
                                                     "plugin install mode is invalid", "mode",
                                                     "Use reject or replace."));
        }
        auto installed = engine.install_plugin(apkg, mode);
        if (installed.is_error()) return command_failure(name, installed.status());
        auto out = command_success(name);
        out["plugin_id"] = installed.value().manifest.plugin_id;
        out["plugin_version"] = installed.value().manifest.version;
        out["abi_version"] = installed.value().manifest.abi_version;
        out["install_root"] = installed.value().install_root.string();
        out["generation"] = installed.value().generation;
        return out;
    }

    if (kind == CommandKind::kUninstallPlugin) {
        const auto plugin_id = command.value("plugin_id", std::string{});
        const auto plugin_version = command.value("plugin_version", std::string{});
        if (plugin_id.empty()) {
            return command_failure(name, command_field_missing(name, "plugin_id"));
        }
        if (plugin_version.empty()) {
            return command_failure(name, command_field_missing(name, "plugin_version"));
        }
        auto removed = engine.uninstall_plugin(plugin_id, plugin_version);
        if (removed.is_error()) return command_failure(name, removed.status());
        auto out = command_success(name);
        out["plugin_id"] = removed.value().plugin_id;
        out["plugin_version"] = removed.value().plugin_version;
        out["former_install_root"] = removed.value().former_install_root.string();
        out["generation"] = removed.value().generation;
        return out;
    }

    if (kind == CommandKind::kCloseSession) {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto status = engine.close_session(session_id);
        if (!status.ok()) return command_failure(name, status);
        return command_success(name);
    }
    return std::nullopt;
}

}  // namespace openocean::app_host
