#include "host_internal.hpp"

namespace openocean::app_host {

Result<CommandKind> parse_command_kind(std::string_view text) {
    static const std::pair<std::string_view, CommandKind> kinds[] = {
        {"performance_policy", CommandKind::kPerformancePolicy},
        {"faults", CommandKind::kFaults},
        {"retry_run_faults", CommandKind::kRetryRunFaults},
        {"plugin_catalog", CommandKind::kPluginCatalog},
        {"plugin_editor_description", CommandKind::kPluginEditorDescription},
        {"apply_blueprint_transaction", CommandKind::kApplyBlueprintTransaction},
        {"apply_graph_patch", CommandKind::kApplyGraphPatch},
        {"autosave_blueprint_asset", CommandKind::kAutosaveBlueprintAsset},
        {"bind_session_to_asset", CommandKind::kBindSessionToAsset},
        {"build_composite_package", CommandKind::kBuildCompositePackage},
        {"build_report", CommandKind::kBuildReport},
        {"close_debug_session", CommandKind::kCloseDebugSession},
        {"close_external_event_input", CommandKind::kCloseExternalEventInput},
        {"close_project", CommandKind::kCloseProject},
        {"close_session", CommandKind::kCloseSession},
        {"connect_blueprint_sockets", CommandKind::kConnectBlueprintSockets},
        {"connect_compatible_fields", CommandKind::kConnectCompatibleFields},
        {"connect_exec_sockets", CommandKind::kConnectExecSockets},
        {"create_blueprint_asset", CommandKind::kCreateBlueprintAsset},
        {"create_flow_node", CommandKind::kCreateFlowNode},
        {"create_node_from_template", CommandKind::kCreateNodeFromTemplate},
        {"create_project", CommandKind::kCreateProject},
        {"create_session", CommandKind::kCreateSession},
        {"create_sink_for_socket", CommandKind::kCreateSinkForSocket},
        {"create_value_control_for_socket", CommandKind::kCreateValueControlForSocket},
        {"debug_call_stack", CommandKind::kDebugCallStack},
        {"debug_continue", CommandKind::kDebugContinue},
        {"debug_status", CommandKind::kDebugStatus},
        {"debug_step_event", CommandKind::kDebugStepEvent},
        {"debug_step_into", CommandKind::kDebugStepInto},
        {"debug_step_over", CommandKind::kDebugStepOver},
        {"debug_watch_values", CommandKind::kDebugWatchValues},
        {"delete_blueprint_asset", CommandKind::kDeleteBlueprintAsset},
        {"derive_composite_to_project", CommandKind::kDeriveCompositeToProject},
        {"diff_blueprint_assets", CommandKind::kDiffBlueprintAssets},
        {"discard_project_recovery_candidate", CommandKind::kDiscardProjectRecoveryCandidate},
        {"empty_project_trash", CommandKind::kEmptyProjectTrash},
        {"events_since", CommandKind::kEventsSince},
        {"export_blueprint_document_json", CommandKind::kExportBlueprintDocumentJson},
        {"export_graph_json", CommandKind::kExportGraphJson},
        {"get_blueprint_asset", CommandKind::kGetBlueprintAsset},
        {"inspect_composite_package", CommandKind::kInspectCompositePackage},
        {"inspect_function_signature", CommandKind::kInspectFunctionSignature},
        {"install_plugin", CommandKind::kInstallPlugin},
        {"language_program_status", CommandKind::kLanguageProgramStatus},
        {"list_blueprint_assets", CommandKind::kListBlueprintAssets},
        {"list_blueprint_node_templates", CommandKind::kListBlueprintNodeTemplates},
        {"list_control_commands", CommandKind::kListControlCommands},
        {"list_interface_bindings", CommandKind::kListInterfaceBindings},
        {"list_sessions", CommandKind::kListSessions},
        {"load_installed_sample", CommandKind::kLoadInstalledSample},
        {"open_project", CommandKind::kOpenProject},
        {"probe", CommandKind::kProbe},
        {"project_history", CommandKind::kProjectHistory},
        {"project_recovery_candidates", CommandKind::kProjectRecoveryCandidates},
        {"project_status", CommandKind::kProjectStatus},
        {"recommend_adapters", CommandKind::kRecommendAdapters},
        {"recover_blueprint_asset", CommandKind::kRecoverBlueprintAsset},
        {"redo_project_transaction", CommandKind::kRedoProjectTransaction},
        {"remove_blueprint_connection", CommandKind::kRemoveBlueprintConnection},
        {"rename_blueprint_asset", CommandKind::kRenameBlueprintAsset},
        {"request_cancel", CommandKind::kRequestCancel},
        {"request_pause", CommandKind::kRequestPause},
        {"resolve_package_dependency_graph", CommandKind::kResolvePackageDependencyGraph},
        {"resource_status", CommandKind::kResourceStatus},
        {"restore_blueprint_asset", CommandKind::kRestoreBlueprintAsset},
        {"resume_run", CommandKind::kResumeRun},
        {"run_blocking", CommandKind::kRunBlocking},
        {"run_blueprint_asset", CommandKind::kRunBlueprintAsset},
        {"run_status", CommandKind::kRunStatus},
        {"run_status_light", CommandKind::kRunStatusLight},
        {"save_project_checkpoint", CommandKind::kSaveProjectCheckpoint},
        {"set_blueprint_document_json", CommandKind::kSetBlueprintDocumentJson},
        {"set_debug_breakpoints", CommandKind::kSetDebugBreakpoints},
        {"set_debug_watches", CommandKind::kSetDebugWatches},
        {"set_graph_execution_model", CommandKind::kSetGraphExecutionModel},
        {"set_graph_json", CommandKind::kSetGraphJson},
        {"simulation_status", CommandKind::kSimulationStatus},
        {"start_debug_run", CommandKind::kStartDebugRun},
        {"start_run", CommandKind::kStartRun},
        {"submit_external_event", CommandKind::kSubmitExternalEvent},
        {"trace_events", CommandKind::kTraceEvents},
        {"trace_summary", CommandKind::kTraceSummary},
        {"undo_project_transaction", CommandKind::kUndoProjectTransaction},
        {"uninstall_plugin", CommandKind::kUninstallPlugin},
        {"update_blueprint_language_contract", CommandKind::kUpdateBlueprintLanguageContract},
        {"update_node_field_value", CommandKind::kUpdateNodeFieldValue},
        {"update_node_plugin_reference", CommandKind::kUpdateNodePluginReference},
        {"validate_blueprint_asset", CommandKind::kValidateBlueprintAsset},
        {"validate_composite_package", CommandKind::kValidateCompositePackage},
        {"validate_graph", CommandKind::kValidateGraph},
    };
    for (const auto& [name, kind] : kinds)
        if (name == text) return Result<CommandKind>::Ok(kind);
    return Result<CommandKind>::Error(host_status(ErrorCode::kInvalidArgument,
                                                  "unknown AppHost command", "command",
                                                  "Use a declared command capability."));
}

[[nodiscard]] std::optional<Json> execute_command(openocean::app::OpenOceanEngine& engine,
                                                  const fs::path& workspace_root,
                                                  const Json& command) try {
    if (!command.is_object()) {
        return command_failure("", host_status(openocean::ErrorCode::kTypeMismatch,
                                               "scenario command must be an object", "commands[]",
                                               "Use object commands."));
    }
    const auto name = command.value("command", std::string{});
    if (name.empty()) {
        return command_failure(name, command_field_missing("command", "command"));
    }

    auto kind = parse_command_kind(name);
    if (!kind.ok()) return command_failure(name, kind.status());
    if (command.contains("required_capabilities")) {
        const auto& capabilities = command.at("required_capabilities");
        if (!capabilities.is_array())
            return command_failure(
                name,
                host_status(ErrorCode::kTypeMismatch, "required_capabilities must be an array",
                            "required_capabilities", "Use capability identifiers."));
        for (const auto& capability : capabilities) {
            if (!capability.is_string() ||
                (capability != "structured_documents.v1" &&
                 capability != "field_path_segments.v1" && capability != "concurrent_commands.v1" &&
                 capability != "plugin_editor_description.v1" &&
                 capability != "independent_control.v1"))
                return command_failure(
                    name,
                    host_status(ErrorCode::kInvalidArgument, "required capability is unsupported",
                                "required_capabilities", "Upgrade the AppHost consumer."));
        }
    }
    auto decoded = CommandRequest::decode(command, kind.value());
    if (!decoded.ok()) return command_failure(name, decoded.status());
    if (kind.value() == CommandKind::kPerformancePolicy)
        return Json{{"command", name}, {"ok", true}, {"policy", engine.performance_policy()}};
    if (kind.value() == CommandKind::kPluginCatalog) {
        auto result = engine.plugin_catalog(command.value("refresh", false));
        if (!result.ok()) return command_failure(name, result.status());
        Json value = std::move(result).value();
        value["command"] = name;
        value["ok"] = true;
        return value;
    }
    if (kind.value() == CommandKind::kFaults)
        return Json{{"command", name}, {"ok", true}, {"faults", engine.faults()}};
    if (kind.value() == CommandKind::kRetryRunFaults) {
        auto status = engine.retry_run_faults(command.at("run_id").get<std::string>());
        if (!status.ok()) return command_failure(name, status);
        return Json{{"command", name}, {"ok", true}, {"retry_accepted", true}};
    }
    if (kind.value() == CommandKind::kPluginEditorDescription) {
        auto result =
            engine.plugin_editor_description(command.at("plugin_id").get<std::string>(),
                                             command.at("plugin_version").get<std::string>());
        if (!result.ok()) return command_failure(name, result.status());
        Json value = result.value();
        value["command"] = name;
        return value;
    }
    if (auto result = session_commands(engine, workspace_root, decoded.value(), kind.value()))
        return result;
    if (auto result = project_commands(engine, workspace_root, decoded.value(), kind.value()))
        return result;
    if (auto result = graph_commands(engine, workspace_root, decoded.value(), kind.value()))
        return result;
    if (auto result = run_commands(engine, workspace_root, decoded.value(), kind.value()))
        return result;
    return command_failure(
        name,
        host_status(openocean::ErrorCode::kInvalidArgument, "unknown scenario command: " + name,
                    "commands[].command", "Use a supported headless host command."));
} catch (const std::exception& error) {
    return command_failure("", host_status(ErrorCode::kTypeMismatch, error.what(), "command",
                                           "Use values matching the declared command schema."));
}

}  // namespace openocean::app_host
