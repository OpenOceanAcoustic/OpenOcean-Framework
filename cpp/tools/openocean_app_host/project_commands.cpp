#include "host_internal.hpp"

namespace openocean::app_host {

std::optional<Json> project_commands(openocean::app::OpenOceanEngine& engine,
                                     const fs::path& workspace_root, const CommandRequest& command,
                                     CommandKind kind) {
    const auto name = command.value("command", std::string{});
    if (kind == CommandKind::kCreateProject || kind == CommandKind::kOpenProject) {
        const auto project_root = resolve_path(workspace_root, command, "project_root");
        if (project_root.empty())
            return command_failure(name, command_field_missing(name, "project_root"));
        openocean::Result<openocean::app::ProjectSummary> result = [&] {
            if (kind == CommandKind::kCreateProject) {
                const auto project_name = command.value("name", std::string{});
                if (project_name.empty())
                    return openocean::Result<openocean::app::ProjectSummary>::Error(
                        command_field_missing(name, "name"));
                return engine.create_project(project_root, project_name);
            }
            const auto mode = command.value("mode", std::string{"read_write"}) == "read_only"
                                  ? openocean::project::ProjectOpenMode::kReadOnly
                                  : openocean::project::ProjectOpenMode::kReadWrite;
            return engine.open_project(project_root, mode);
        }();
        if (result.is_error()) return command_failure(name, result.status());
        auto out = command_success(name);
        out["project"] = project_summary_json(result.value());
        return out;
    }

    if (kind == CommandKind::kCloseProject) {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        auto status = engine.close_project(project_id);
        return status.ok() ? std::optional<Json>(command_success(name))
                           : std::optional<Json>(command_failure(name, status));
    }

    if (kind == CommandKind::kProjectStatus) {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        auto status = engine.project_status(project_id);
        if (status.is_error()) return command_failure(name, status.status());
        auto out = command_success(name);
        out["project"] = project_summary_json(status.value());
        return out;
    }

    if (kind == CommandKind::kInspectCompositePackage ||
        kind == CommandKind::kResolvePackageDependencyGraph) {
        const auto plugin_id = command.value("plugin_id", std::string{});
        const auto plugin_version = command.value("plugin_version", std::string{});
        if (plugin_id.empty()) {
            return command_failure(name, command_field_missing(name, "plugin_id"));
        }
        if (kind == CommandKind::kInspectCompositePackage) {
            auto inspection = engine.inspect_composite_package(plugin_id, plugin_version);
            if (inspection.is_error()) return command_failure(name, inspection.status());
            auto out = command_success(name);
            out["inspection"] = composite_inspection_json(inspection.value());
            return out;
        }
        auto graph = engine.resolve_package_dependency_graph(plugin_id, plugin_version);
        if (graph.is_error()) return command_failure(name, graph.status());
        auto out = command_success(name);
        out["dependency_graph"] = dependency_graph_json(graph.value());
        return out;
    }

    if (kind == CommandKind::kDeriveCompositeToProject) {
        openocean::app::DeriveCompositeRequest request;
        request.project_id = command.value("project_id", std::string{});
        request.plugin_id = command.value("plugin_id", std::string{});
        request.plugin_version = command.value("plugin_version", std::string{});
        request.relative_asset_root = command.value("relative_asset_root", std::string{});
        request.author = command.value("author", std::string{"app_host"});
        if (request.project_id.empty()) {
            return command_failure(name, command_field_missing(name, "project_id"));
        }
        if (request.plugin_id.empty()) {
            return command_failure(name, command_field_missing(name, "plugin_id"));
        }
        auto result = engine.derive_composite_to_project(std::move(request));
        if (result.is_error()) return command_failure(name, result.status());
        Json asset_ids = Json::array();
        for (const auto& asset_id : result.value().asset_ids) {
            asset_ids.push_back(asset_id.value());
        }
        auto out = command_success(name);
        out["derivation"] =
            Json{{"source_plugin_id", result.value().source_plugin_id},
                 {"source_plugin_version", result.value().source_plugin_version},
                 {"source_package_digest", result.value().source_package_digest},
                 {"root_asset_id", result.value().root_asset_id.value()},
                 {"asset_ids", std::move(asset_ids)},
                 {"transaction", transaction_result_json(result.value().transaction)}};
        return out;
    }

    if (kind == CommandKind::kBuildCompositePackage) {
        openocean::app::BuildCompositeRequest request;
        request.project_id = command.value("project_id", std::string{});
        request.source_plugin_id = command.value("source_plugin_id", std::string{});
        request.source_plugin_version = command.value("source_plugin_version", std::string{});
        const auto project_root_asset_id = command.value("project_root_asset_id", std::string{});
        if (!project_root_asset_id.empty()) {
            auto parsed = openocean::project::AssetId::parse(project_root_asset_id);
            if (parsed.is_error()) return command_failure(name, parsed.status());
            request.project_root_asset_id = std::move(parsed).value();
        }
        request.plugin_id = command.value("plugin_id", std::string{});
        request.plugin_version = command.value("plugin_version", std::string{});
        request.display_name = command.value("display_name", std::string{});
        request.output_path = command.value("output_path", std::string{});
        request.bundle_dependencies = command.value("bundle_dependencies", false);
        auto bindings = parse_composite_bindings(command);
        if (bindings.is_error()) return command_failure(name, bindings.status());
        request.public_bindings = std::move(bindings).value();
        if (request.project_id.empty()) {
            return command_failure(name, command_field_missing(name, "project_id"));
        }
        if (request.source_plugin_id.empty() && request.project_root_asset_id.empty()) {
            return command_failure(
                name, command_field_missing(name, "source_plugin_id or project_root_asset_id"));
        }
        if (request.plugin_id.empty() || request.plugin_version.empty() ||
            request.display_name.empty() || request.output_path.empty()) {
            return command_failure(
                name,
                command_field_missing(name, "plugin_id/plugin_version/display_name/output_path"));
        }
        auto result = engine.build_composite_package(std::move(request));
        if (result.is_error()) return command_failure(name, result.status());
        auto out = command_success(name);
        out["build"] =
            Json{{"package_path", result.value().package_path.generic_string()},
                 {"package_digest", result.value().package_digest},
                 {"validation",
                  openocean::plugin::apkg_validation_report_to_json(result.value().validation)}};
        return out;
    }

    if (kind == CommandKind::kValidateCompositePackage) {
        const auto package_path = resolve_path(workspace_root, command, "package_path");
        if (package_path.empty()) {
            return command_failure(name, command_field_missing(name, "package_path"));
        }
        auto profile = openocean::plugin::parse_apkg_validation_profile(
            command.value("profile", std::string{"static"}));
        if (profile.is_error()) return command_failure(name, profile.status());
        auto report = engine.validate_composite_package(package_path, profile.value());
        auto out = command_success(name);
        out["validation"] = openocean::plugin::apkg_validation_report_to_json(report);
        if (!report.ok()) {
            return command_failure(name, report.status);
        }
        return out;
    }

    if (kind == CommandKind::kListBlueprintAssets) {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        auto assets =
            engine.list_blueprint_assets(project_id, command.value("include_deleted", false));
        if (assets.is_error()) return command_failure(name, assets.status());
        auto out = command_success(name);
        out["assets"] = Json::array();
        for (const auto& asset : assets.value()) out["assets"].push_back(asset_summary_json(asset));
        return out;
    }

    if (kind == CommandKind::kGetBlueprintAsset) {
        const auto project_id = command.value("project_id", std::string{});
        auto asset_id =
            openocean::project::AssetId::parse(command.value("asset_id", std::string{}));
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        if (!asset_id.ok()) return command_failure(name, asset_id.status());
        auto asset = engine.get_blueprint_asset(project_id, asset_id.value());
        if (!asset.ok()) return command_failure(name, asset.status());
        auto out = command_success(name);
        out["asset"] = asset.value().to_json_value();
        return out;
    }

    if (kind == CommandKind::kCreateBlueprintAsset) {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        openocean::project::BlueprintAsset asset;
        if (command.contains("asset")) {
            auto parsed =
                command.at("asset").is_string()
                    ? openocean::project::BlueprintAsset::from_json(
                          command.at("asset").get<std::string>())
                    : openocean::project::BlueprintAsset::from_json_value(command.at("asset"));
            if (!parsed.ok()) return command_failure(name, parsed.status());
            asset = std::move(parsed).value();
        } else {
            const auto requested_id = command.value("asset_id", std::string{});
            auto asset_id = requested_id.empty() ? openocean::project::AssetId::generate()
                                                 : openocean::project::AssetId::parse(requested_id);
            if (!asset_id.ok()) return command_failure(name, asset_id.status());
            asset.asset_id = std::move(asset_id).value();
            asset.asset_type = command.value("asset_type", std::string{"workflow_blueprint"});
            asset.display_name = command.value("display_name", std::string{});
            openocean::blueprint::Graph graph;
            graph.id = "asset." + asset.asset_id.value();
            auto document = openocean::blueprint::BlueprintDocument::from_graph(std::move(graph));
            if (!document.ok()) return command_failure(name, document.status());
            asset.document = std::move(document).value();
            if (command.contains("language")) {
                try {
                    asset.language = command.at("language")
                                         .get<openocean::blueprint::BlueprintLanguageContract>();
                } catch (const Json::exception&) {
                    return command_failure(
                        name, host_status(openocean::ErrorCode::kSchemaViolation,
                                          "language contract is malformed", "language",
                                          "Use the typed Blueprint language contract schema."));
                }
            }
        }
        auto relative_path = fs::path(command.value(
            "relative_path", "Assets/Blueprints/" + asset.asset_id.value() + ".oobp.json"));
        std::optional<std::uint64_t> expected_sequence;
        if (command.contains("expected_sequence")) {
            expected_sequence = command.value("expected_sequence", std::uint64_t{0});
        }
        const auto asset_id_text = asset.asset_id.value();
        auto result = engine.create_blueprint_asset(
            project_id, std::move(asset), std::move(relative_path),
            command.value("author", std::string{"app_host"}), expected_sequence);
        if (!result.ok()) return command_failure(name, result.status());
        auto out = command_success(name);
        out["asset_id"] = asset_id_text;
        out["transaction"] = transaction_result_json(result.value());
        return out;
    }

    if (kind == CommandKind::kRenameBlueprintAsset || kind == CommandKind::kDeleteBlueprintAsset ||
        kind == CommandKind::kRestoreBlueprintAsset ||
        kind == CommandKind::kUpdateBlueprintLanguageContract) {
        const auto project_id = command.value("project_id", std::string{});
        auto asset_id =
            openocean::project::AssetId::parse(command.value("asset_id", std::string{}));
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        if (!asset_id.ok()) return command_failure(name, asset_id.status());
        const auto author = command.value("author", std::string{"app_host"});
        std::optional<std::uint64_t> expected_revision;
        if (command.contains("expected_revision")) {
            expected_revision = command.value("expected_revision", std::uint64_t{0});
        }
        openocean::Result<openocean::project::TransactionResult> result = [&] {
            if (kind == CommandKind::kRenameBlueprintAsset) {
                return engine.rename_blueprint_asset(
                    project_id, asset_id.value(), command.value("display_name", std::string{}),
                    command.value("relative_path", std::string{}), author, expected_revision);
            }
            if (kind == CommandKind::kDeleteBlueprintAsset) {
                return engine.delete_blueprint_asset(project_id, asset_id.value(), author,
                                                     expected_revision);
            }
            if (kind == CommandKind::kRestoreBlueprintAsset) {
                return engine.restore_blueprint_asset(project_id, asset_id.value(), author);
            }
            if (!command.contains("language") || !command.at("language").is_object()) {
                return openocean::Result<openocean::project::TransactionResult>::Error(
                    command_field_missing(name, "language"));
            }
            try {
                auto language =
                    command.at("language").get<openocean::blueprint::BlueprintLanguageContract>();
                return engine.update_blueprint_language_contract(
                    project_id, asset_id.value(), std::move(language), author, expected_revision);
            } catch (const Json::exception&) {
                return openocean::Result<openocean::project::TransactionResult>::Error(host_status(
                    openocean::ErrorCode::kSchemaViolation, "language contract is malformed",
                    "language", "Use the typed Blueprint language contract schema."));
            }
        }();
        if (!result.ok()) return command_failure(name, result.status());
        auto out = command_success(name);
        out["transaction"] = transaction_result_json(result.value());
        return out;
    }

    if (kind == CommandKind::kUndoProjectTransaction ||
        kind == CommandKind::kRedoProjectTransaction) {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        const auto author = command.value("author", std::string{"app_host"});
        auto result = kind == CommandKind::kUndoProjectTransaction
                          ? engine.undo_project_transaction(project_id, author)
                          : engine.redo_project_transaction(project_id, author);
        if (result.is_error()) return command_failure(name, result.status());
        auto out = command_success(name);
        out["transaction"] = transaction_result_json(result.value());
        return out;
    }

    if (kind == CommandKind::kProjectHistory) {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        auto history = engine.project_history(project_id);
        if (history.is_error()) return command_failure(name, history.status());
        auto out = command_success(name);
        out["transactions"] = Json::array();
        for (const auto& record : history.value())
            out["transactions"].push_back(transaction_record_json(record));
        return out;
    }

    if (kind == CommandKind::kSaveProjectCheckpoint) {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        auto status = engine.save_project_checkpoint(project_id);
        return status.ok() ? std::optional<Json>(command_success(name))
                           : std::optional<Json>(command_failure(name, status));
    }

    if (kind == CommandKind::kAutosaveBlueprintAsset) {
        const auto project_id = command.value("project_id", std::string{});
        auto asset_id =
            openocean::project::AssetId::parse(command.value("asset_id", std::string{}));
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        if (asset_id.is_error()) return command_failure(name, asset_id.status());
        auto candidate = engine.autosave_blueprint_asset(project_id, asset_id.value());
        if (candidate.is_error()) return command_failure(name, candidate.status());
        auto out = command_success(name);
        out["candidate_id"] = candidate.value().candidate_id.value();
        out["asset_id"] = candidate.value().asset_id.value();
        out["sequence"] = candidate.value().sequence;
        out["transaction_hash"] = candidate.value().transaction_hash;
        return out;
    }

    if (kind == CommandKind::kProjectRecoveryCandidates) {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        auto candidates = engine.project_recovery_candidates(project_id);
        if (candidates.is_error()) return command_failure(name, candidates.status());
        auto out = command_success(name);
        out["candidates"] = Json::array();
        for (const auto& candidate : candidates.value()) {
            out["candidates"].push_back(Json{{"candidate_id", candidate.candidate_id.value()},
                                             {"asset_id", candidate.asset_id.value()},
                                             {"sequence", candidate.sequence},
                                             {"transaction_hash", candidate.transaction_hash}});
        }
        return out;
    }

    if (kind == CommandKind::kRecoverBlueprintAsset ||
        kind == CommandKind::kDiscardProjectRecoveryCandidate) {
        const auto project_id = command.value("project_id", std::string{});
        auto candidate_id =
            openocean::project::AssetId::parse(command.value("candidate_id", std::string{}));
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        if (candidate_id.is_error()) return command_failure(name, candidate_id.status());
        if (kind == CommandKind::kDiscardProjectRecoveryCandidate) {
            auto status =
                engine.discard_project_recovery_candidate(project_id, candidate_id.value());
            return status.ok() ? std::optional<Json>(command_success(name))
                               : std::optional<Json>(command_failure(name, status));
        }
        auto result = engine.recover_blueprint_asset(
            project_id, candidate_id.value(), command.value("author", std::string{"app_host"}));
        if (result.is_error()) return command_failure(name, result.status());
        auto out = command_success(name);
        out["transaction"] = transaction_result_json(result.value());
        return out;
    }

    if (kind == CommandKind::kEmptyProjectTrash) {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        auto result = engine.empty_project_trash(project_id);
        if (result.is_error()) return command_failure(name, result.status());
        auto out = command_success(name);
        out["purged_count"] = result.value();
        return out;
    }

    if (kind == CommandKind::kDiffBlueprintAssets) {
        const auto project_id = command.value("project_id", std::string{});
        auto before =
            openocean::project::AssetId::parse(command.value("before_asset_id", std::string{}));
        auto after =
            openocean::project::AssetId::parse(command.value("after_asset_id", std::string{}));
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        if (before.is_error()) return command_failure(name, before.status());
        if (after.is_error()) return command_failure(name, after.status());
        auto diff = engine.diff_blueprint_assets(project_id, before.value(), after.value());
        if (diff.is_error()) return command_failure(name, diff.status());
        auto out = command_success(name);
        out["entries"] = Json::array();
        for (const auto& entry : diff.value().entries) {
            out["entries"].push_back(Json{{"kind", static_cast<std::uint32_t>(entry.kind)},
                                          {"object_kind", entry.object_kind},
                                          {"object_id", entry.object_id},
                                          {"field_path", entry.field_path},
                                          {"before_digest", entry.before_digest},
                                          {"after_digest", entry.after_digest}});
        }
        return out;
    }

    if (kind == CommandKind::kValidateBlueprintAsset || kind == CommandKind::kRunBlueprintAsset ||
        kind == CommandKind::kInspectFunctionSignature ||
        kind == CommandKind::kListInterfaceBindings) {
        const auto project_id = command.value("project_id", std::string{});
        auto asset_id =
            openocean::project::AssetId::parse(command.value("asset_id", std::string{}));
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        if (!asset_id.ok()) return command_failure(name, asset_id.status());
        auto out = command_success(name);
        if (kind == CommandKind::kValidateBlueprintAsset) {
            auto result = engine.validate_blueprint_asset(project_id, asset_id.value());
            out["result"] = runner_result_json(result);
            out["validation_ok"] = result.ok();
        } else if (kind == CommandKind::kRunBlueprintAsset) {
            auto result = engine.run_blueprint_asset(
                project_id, asset_id.value(), run_options_from_command(workspace_root, command));
            if (!result.ok()) return command_failure(name, result.status());
            out["result"] = run_status_json(result.value());
            out["run_ok"] = result.value().ok();
        } else if (kind == CommandKind::kInspectFunctionSignature) {
            auto signature = engine.inspect_function_signature(project_id, asset_id.value());
            if (!signature.ok()) return command_failure(name, signature.status());
            nlohmann::json serialized = signature.value();
            out["signature"] = Json(serialized);
        } else {
            auto bindings = engine.list_interface_bindings(project_id, asset_id.value());
            if (!bindings.ok()) return command_failure(name, bindings.status());
            nlohmann::json serialized = bindings.value();
            out["bindings"] = Json(serialized);
        }
        return out;
    }
    return std::nullopt;
}

}  // namespace openocean::app_host
