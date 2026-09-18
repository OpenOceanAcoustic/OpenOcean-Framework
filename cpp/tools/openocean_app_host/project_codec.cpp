#include "host_internal.hpp"

namespace openocean::app_host {

[[nodiscard]] Json project_summary_json(const openocean::app::ProjectSummary& summary) {
    return Json{
        {"project_id", summary.project_id},
        {"name", summary.name},
        {"root", summary.root.string()},
        {"mode", summary.mode == openocean::project::ProjectOpenMode::kReadWrite ? "read_write"
                                                                                 : "read_only"},
        {"journal_sequence", summary.journal_sequence},
        {"active_asset_count", summary.active_asset_count},
        {"transactions_since_autosave", summary.transactions_since_autosave},
        {"autosave_healthy", summary.autosave_healthy},
        {"autosave_error", summary.autosave_error}};
}

[[nodiscard]] Json asset_summary_json(const openocean::project::WorkingAssetSummary& summary) {
    return Json{{"asset_id", summary.asset_id.value()},
                {"asset_type", summary.asset_type},
                {"relative_path", summary.relative_path},
                {"display_name", summary.display_name},
                {"revision", summary.revision},
                {"content_digest", summary.content_digest},
                {"deleted", summary.deleted}};
}

[[nodiscard]] Json transaction_result_json(const openocean::project::TransactionResult& result) {
    Json affected = Json::array();
    for (const auto& asset_id : result.affected_assets) affected.push_back(asset_id.value());
    return Json{{"transaction_id", result.transaction_id.value()},
                {"sequence", result.sequence},
                {"record_hash", result.record_hash},
                {"affected_assets", std::move(affected)}};
}

[[nodiscard]] Json transaction_record_json(const openocean::project::TransactionRecord& record) {
    Json affected = Json::array();
    for (const auto& asset_id : record.affected_assets) affected.push_back(asset_id.value());
    return Json{{"transaction_id", record.transaction_id.value()},
                {"sequence", record.sequence},
                {"author", record.author},
                {"timestamp_utc_ms", record.timestamp_utc_ms},
                {"relation", static_cast<std::uint32_t>(record.relation)},
                {"target_transaction_id", record.target_transaction_id.has_value()
                                              ? Json(record.target_transaction_id->value())
                                              : Json(nullptr)},
                {"previous_hash", record.previous_hash},
                {"record_hash", record.record_hash},
                {"affected_assets", std::move(affected)}};
}

[[nodiscard]] Json composite_asset_json(const openocean::plugin::CompositeAssetSpec& asset) {
    return Json{{"asset_path", asset.asset_path},
                {"asset_id", asset.asset_id},
                {"asset_type", asset.asset_type},
                {"content_digest", asset.content_digest},
                {"execution_digest", asset.execution_digest}};
}

[[nodiscard]] Json composite_binding_json(
    const openocean::plugin::CompositePublicPortBinding& binding) {
    return Json{
        {"public_pin_id", binding.public_pin_id},
        {"direction", std::string(openocean::plugin::to_string(binding.direction))},
        {"kind", std::string(openocean::plugin::to_string(binding.kind))},
        {"schema_id", binding.schema_id},
        {"type_id", binding.type_id},
        {"internal_asset_id", binding.internal_asset_id},
        {"internal_node_id", binding.internal_node_id},
        {"internal_pin_id", binding.internal_pin_id},
        {"path", binding.path
                     ? binding.path->to_json()
                     : core::FieldPath::parse_legacy_dot(binding.field_path).value().to_json()}};
}

[[nodiscard]] Json dependency_json(const openocean::plugin::PluginDependencySpec& dependency) {
    return Json{{"plugin_id", dependency.plugin_id},
                {"version", dependency.version},
                {"package_digest", dependency.package_digest},
                {"interface_hash", dependency.interface_hash}};
}

[[nodiscard]] Json composite_inspection_json(
    const openocean::app::CompositePackageInspection& inspection) {
    Json documents = Json::object();
    for (const auto& [id, document] : inspection.assets_by_id) {
        documents[id] = document.to_json_value();
    }
    Json assets = Json::array();
    for (const auto& asset : inspection.assets) assets.push_back(composite_asset_json(asset));
    Json bindings = Json::array();
    for (const auto& binding : inspection.public_bindings) {
        bindings.push_back(composite_binding_json(binding));
    }
    Json dependencies = Json::array();
    for (const auto& dependency : inspection.dependencies) {
        dependencies.push_back(dependency_json(dependency));
    }
    return Json{{"plugin_id", inspection.plugin_id},
                {"plugin_version", inspection.plugin_version},
                {"package_digest", inspection.package_digest},
                {"root_asset_id", inspection.root_asset_id},
                {"root_content_digest", inspection.root_content_digest},
                {"root_execution_digest", inspection.root_execution_digest},
                {"max_call_depth", inspection.max_call_depth},
                {"assets", std::move(assets)},
                {"asset_documents", std::move(documents)},
                {"public_bindings", std::move(bindings)},
                {"dependencies", std::move(dependencies)}};
}

[[nodiscard]] Json dependency_graph_json(const openocean::app::CompositeDependencyGraph& graph) {
    Json nodes = Json::array();
    for (const auto& node : graph.nodes) {
        nodes.push_back(Json{{"plugin_id", node.plugin_id},
                             {"plugin_version", node.plugin_version},
                             {"package_digest", node.package_digest},
                             {"interface_hash", node.interface_hash},
                             {"composite", node.composite},
                             {"dependencies", node.dependencies}});
    }
    return Json{{"root", graph.root}, {"nodes", std::move(nodes)}};
}

[[nodiscard]] openocean::Result<std::vector<openocean::plugin::CompositePublicPortBinding>>
parse_composite_bindings(const CommandRequest& command) {
    std::vector<openocean::plugin::CompositePublicPortBinding> bindings;
    if (!command.contains("public_bindings")) {
        return openocean::Result<decltype(bindings)>::Ok(std::move(bindings));
    }
    if (!command.at("public_bindings").is_array()) {
        return openocean::Result<decltype(bindings)>::Error(host_status(
            openocean::ErrorCode::kTypeMismatch, "public_bindings must be an array",
            "public_bindings", "Provide explicit composite public port binding objects."));
    }
    for (const auto& value : command.at("public_bindings")) {
        if (!value.is_object()) {
            return openocean::Result<decltype(bindings)>::Error(host_status(
                openocean::ErrorCode::kTypeMismatch, "composite public binding must be an object",
                "public_bindings[]", "Provide one typed public port binding per item."));
        }
        openocean::plugin::CompositePublicPortBinding binding;
        binding.public_pin_id = value.value("public_pin_id", std::string{});
        binding.direction = openocean::plugin::composite_port_direction_from_string(
            value.value("direction", std::string{}));
        binding.kind =
            openocean::plugin::composite_port_kind_from_string(value.value("kind", std::string{}));
        binding.schema_id = value.value("schema_id", std::string{});
        binding.type_id = value.value("type_id", std::string{});
        binding.internal_asset_id = value.value("internal_asset_id", std::string{});
        binding.internal_node_id = value.value("internal_node_id", std::string{});
        binding.internal_pin_id = value.value("internal_pin_id", std::string{});
        auto path = field_path_value(value, "path", "field_path");
        if (!path.ok()) return openocean::Result<decltype(bindings)>::Error(path.status());
        binding.path = path.value();
        bindings.push_back(std::move(binding));
    }
    return openocean::Result<decltype(bindings)>::Ok(std::move(bindings));
}

[[nodiscard]] openocean::Result<openocean::project::BlueprintTransaction>
parse_blueprint_transaction(const CommandRequest& command) {
    if (!command.contains("transaction") || !command["transaction"].is_object()) {
        return openocean::Result<openocean::project::BlueprintTransaction>::Error(
            command_field_missing("apply_blueprint_transaction", "transaction"));
    }
    const auto& value = command["transaction"];
    openocean::project::BlueprintTransaction transaction;
    auto transaction_id = value.value("transaction_id", std::string{});
    if (transaction_id.empty()) {
        auto generated = openocean::project::AssetId::generate();
        if (generated.is_error())
            return openocean::Result<openocean::project::BlueprintTransaction>::Error(
                generated.status());
        transaction.transaction_id = std::move(generated).value();
    } else {
        auto parsed = openocean::project::AssetId::parse(transaction_id);
        if (parsed.is_error())
            return openocean::Result<openocean::project::BlueprintTransaction>::Error(
                parsed.status());
        transaction.transaction_id = std::move(parsed).value();
    }
    transaction.author = value.value("author", std::string{"app_host"});
    if (value.contains("expected_sequence")) {
        if (!value["expected_sequence"].is_number_unsigned()) {
            return openocean::Result<openocean::project::BlueprintTransaction>::Error(host_status(
                openocean::ErrorCode::kTypeMismatch, "expected_sequence must be unsigned",
                "transaction.expected_sequence", "Use the latest project journal sequence."));
        }
        transaction.expected_sequence = value["expected_sequence"].get<std::uint64_t>();
    }
    if (!value.contains("commands") || !value["commands"].is_array()) {
        return openocean::Result<openocean::project::BlueprintTransaction>::Error(
            host_status(openocean::ErrorCode::kFieldMissing, "transaction commands are required",
                        "transaction.commands", "Provide one or more asset commands."));
    }
    for (const auto& item : value["commands"]) {
        if (!item.is_object())
            return openocean::Result<openocean::project::BlueprintTransaction>::Error(
                host_status(openocean::ErrorCode::kTypeMismatch, "asset command must be an object",
                            "transaction.commands", "Use typed asset command objects."));
        auto asset_id = openocean::project::AssetId::parse(item.value("asset_id", std::string{}));
        if (asset_id.is_error())
            return openocean::Result<openocean::project::BlueprintTransaction>::Error(
                asset_id.status());
        openocean::project::AssetCommand asset_command;
        asset_command.asset_id = std::move(asset_id).value();
        const auto kind = item.value("kind", std::string{});
        if (kind == "create" || kind == "replace_document") {
            asset_command.kind = kind == "create"
                                     ? openocean::project::AssetCommandKind::kCreate
                                     : openocean::project::AssetCommandKind::kReplaceDocument;
            if (!item.contains("asset"))
                return openocean::Result<openocean::project::BlueprintTransaction>::Error(
                    command_field_missing(kind, "asset"));
            auto asset = item["asset"].is_string()
                             ? openocean::project::BlueprintAsset::from_json(
                                   item["asset"].get<std::string>())
                             : openocean::project::BlueprintAsset::from_json_value(item["asset"]);
            if (asset.is_error())
                return openocean::Result<openocean::project::BlueprintTransaction>::Error(
                    asset.status());
            asset_command.asset = std::move(asset).value();
        } else if (kind == "apply_graph_patch") {
            asset_command.kind = openocean::project::AssetCommandKind::kApplyGraphPatch;
            auto decoded_patch = CommandRequest::decode(item, CommandKind::kApplyGraphPatch);
            if (!decoded_patch.ok())
                return openocean::Result<openocean::project::BlueprintTransaction>::Error(
                    decoded_patch.status());
            auto patch = parse_graph_patch(decoded_patch.value());
            if (patch.is_error())
                return openocean::Result<openocean::project::BlueprintTransaction>::Error(
                    patch.status());
            asset_command.patch = std::move(patch).value();
        } else if (kind == "rename")
            asset_command.kind = openocean::project::AssetCommandKind::kRename;
        else if (kind == "delete")
            asset_command.kind = openocean::project::AssetCommandKind::kDelete;
        else if (kind == "restore")
            asset_command.kind = openocean::project::AssetCommandKind::kRestore;
        else if (kind == "set_metadata")
            asset_command.kind = openocean::project::AssetCommandKind::kSetMetadata;
        else
            return openocean::Result<openocean::project::BlueprintTransaction>::Error(host_status(
                openocean::ErrorCode::kInvalidArgument, "unknown asset command kind: " + kind,
                "transaction.commands.kind", "Use a supported project asset command."));
        if (item.contains("expected_revision"))
            asset_command.expected_revision = item["expected_revision"].get<std::uint64_t>();
        asset_command.relative_path = item.value("relative_path", std::string{});
        asset_command.display_name = item.value("display_name", std::string{});
        transaction.commands.push_back(std::move(asset_command));
    }
    return openocean::Result<openocean::project::BlueprintTransaction>::Ok(std::move(transaction));
}

}  // namespace openocean::app_host
