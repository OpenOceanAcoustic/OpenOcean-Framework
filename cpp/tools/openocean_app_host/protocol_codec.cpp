#include <cmath>

#include "host_internal.hpp"
#include "openocean/contracts/domain_contract.hpp"

namespace openocean::app_host {
Result<Json> structured_field(const Json& object, std::string_view key,
                              std::string_view legacy_key) {
    if (object.contains(key) && object.contains(legacy_key))
        return Result<Json>::Error(host_status(
            ErrorCode::kInvalidArgument, "dual structured and legacy representations are forbidden",
            std::string(key), "Send only one representation."));
    if (object.contains(key)) return Result<Json>::Ok(object.at(key));
    if (!object.contains(legacy_key))
        return Result<Json>::Error(host_status(ErrorCode::kFieldMissing,
                                               "structured field is missing", std::string(key),
                                               "Provide the field."));
    const auto& legacy = object.at(legacy_key);
    if (!legacy.is_string()) return Result<Json>::Ok(legacy);
    auto value = contracts::parse_contract_json(legacy.get_ref<const std::string&>());
    if (!value.ok()) return Result<Json>::Error(value.status());
    return Result<Json>::Ok(value.value());
}
Result<core::FieldPath> field_path_value(const Json& object, std::string_view key,
                                         std::string_view legacy_key) {
    if (object.contains(key) && object.contains(legacy_key))
        return Result<core::FieldPath>::Error(host_status(
            ErrorCode::kInvalidArgument, "dual field path representations are forbidden",
            std::string(key), "Send segment arrays only."));
    if (object.contains(key)) return core::FieldPath::from_json(object.at(key));
    if (object.contains(legacy_key) && !object.at(legacy_key).is_string())
        return Result<core::FieldPath>::Error(
            host_status(ErrorCode::kTypeMismatch, "legacy field path must be a string",
                        std::string(legacy_key), "Use path segments."));
    return core::FieldPath::parse_legacy_dot(object.value(std::string(legacy_key), std::string{}));
}

Result<CommandRequest> CommandRequest::decode(const Json& wire, CommandKind command_kind) try {
    static const std::set<std::string> text_fields{"id",
                                                   "command",
                                                   "after_asset_id",
                                                   "asset_id",
                                                   "asset_type",
                                                   "author",
                                                   "before_asset_id",
                                                   "candidate_id",
                                                   "control_kind",
                                                   "debug_session_id",
                                                   "display_name",
                                                   "edge_id",
                                                   "event_id",
                                                   "event_name",
                                                   "execution_model",
                                                   "kind",
                                                   "mode",
                                                   "name",
                                                   "node_id",
                                                   "output_path",
                                                   "pin_id",
                                                   "plugin_id",
                                                   "plugin_version",
                                                   "profile",
                                                   "project_id",
                                                   "project_root_asset_id",
                                                   "reason",
                                                   "relative_asset_root",
                                                   "relative_path",
                                                   "run_id",
                                                   "session_id",
                                                   "sink_kind",
                                                   "source_node_id",
                                                   "source_pin_id",
                                                   "source_plugin_id",
                                                   "source_plugin_version",
                                                   "source_schema_id",
                                                   "target_node_id",
                                                   "target_pin_id",
                                                   "target_schema_id",
                                                   "template_id",
                                                   "workflow_name",
                                                   "snapshot",
                                                   "report",
                                                   "trace",
                                                   "cache_root",
                                                   "resume_snapshot",
                                                   "apkg",
                                                   "project_root",
                                                   "package_path",
                                                   "graph_path",
                                                   "document_path"};
    static const std::set<std::string> boolean_fields{"refresh", "bundle_dependencies", "include_deleted",
                                                      "write_report", "write_trace"};
    static const std::set<std::string> unsigned_fields{"expected_revision", "expected_sequence",
                                                       "sequence", "after_sequence", "limit", "deadline_unix_ms", "host_generation"};
    static const std::set<std::string> signed_fields{"time_ns", "priority", "pause_timeout_ms"};
    static const std::set<std::string> number_fields{"position_x", "position_y"};
    static const std::set<std::string> array_fields{
        "operations", "selected_connections", "public_bindings", "breakpoints", "watches",
        "channels",   "required_capabilities"};
    static const std::set<std::string> object_fields{"graph",    "blueprint_document", "asset",
                                                     "language", "transaction",        "simulation",
                                                     "template"};
    if (wire.contains("template") && wire.contains("template_id"))
        return Result<CommandRequest>::Error(
            host_status(ErrorCode::kInvalidArgument, "dual template representations", "template",
                        "Send one template reference."));
    Json fields = wire;  // Owned boundary work buffer; never retained by domain handlers.
    for (const auto& [current, legacy] :
         {std::pair{"graph", "graph_json"},
          std::pair{"blueprint_document", "blueprint_document_json"}}) {
        if (!fields.contains(current) && !fields.contains(legacy)) continue;
        auto decoded = structured_field(fields, current, legacy);
        if (!decoded.ok()) return Result<CommandRequest>::Error(decoded.status());
        fields.erase(legacy);
        fields[current] = std::move(decoded).value();
    }
    // The old asset DTO allowed an encoded document. Only this boundary interprets it.
    if (fields.contains("asset") && fields.at("asset").is_string()) {
        auto decoded =
            contracts::parse_contract_json(fields.at("asset").get_ref<const std::string&>());
        if (!decoded.ok()) return Result<CommandRequest>::Error(decoded.status());
        fields["asset"] = std::move(decoded).value();
    }
    if (command_kind == CommandKind::kOpenProject && fields.contains("mode") &&
        fields.at("mode") != "read_only" && fields.at("mode") != "read_write")
        throw std::invalid_argument("project mode must be read_only or read_write");
    CommandRequest result;
    result.kind = command_kind;
    if (fields.contains("template")) {
        const auto& reference = fields.at("template");
        if (!reference.is_object()) throw std::invalid_argument("template must be an object");
        result.selected_template =
            app::NodeTemplateReference{reference.at("plugin_id").get<std::string>(),
                                       reference.at("plugin_version").get<std::string>(),
                                       reference.at("manifest_node_id").get<std::string>(),
                                       reference.value("target_asset_id", std::string{})};
        if (result.selected_template->plugin_id.empty() ||
            result.selected_template->plugin_version.empty() ||
            result.selected_template->manifest_node_id.empty())
            throw std::invalid_argument("template identity components must be nonempty");
        fields.erase("template");
    }
    for (const auto& [current, legacy] :
         {std::pair{"source_path", "source_field"}, std::pair{"target_path", "target_field"},
          std::pair{"path", "field_path"}}) {
        if (std::string_view(current) == "path" &&
            command_kind == CommandKind::kCreateSinkForSocket)
            continue;
        if (!fields.contains(current) && !fields.contains(legacy)) continue;
        auto decoded = field_path_value(fields, current, legacy);
        if (!decoded.ok()) return Result<CommandRequest>::Error(decoded.status());
        result.paths.emplace(current, std::move(decoded).value());
        fields.erase(current);
        fields.erase(legacy);
    }
    const auto fail = [](const std::string& field, std::string message) {
        return Result<CommandRequest>::Error(
            host_status(ErrorCode::kTypeMismatch, std::move(message), field,
                        "Use the declared AppHost request field type."));
    };
    for (const auto& [key, value] : fields.items()) {
        if (text_fields.contains(key) ||
            (key == "path" && command_kind == CommandKind::kCreateSinkForSocket)) {
            if (!value.is_string()) return fail(key, "request field must be text");
            result.scalars.emplace(key, value.get<std::string>());
        } else if (boolean_fields.contains(key)) {
            if (!value.is_boolean()) return fail(key, "request field must be boolean");
            result.scalars.emplace(key, value.get<bool>());
        } else if (unsigned_fields.contains(key)) {
            if (value.is_null() && (key == "expected_revision" || key == "expected_sequence"))
                continue;
            if (!value.is_number_unsigned() &&
                (!value.is_number_integer() || value.get<std::int64_t>() < 0))
                return fail(key, "request field must be a nonnegative integer");
            result.scalars.emplace(key, value.get<std::uint64_t>());
        } else if (signed_fields.contains(key)) {
            if (!value.is_number_integer() ||
                (value.is_number_unsigned() &&
                 value.get<std::uint64_t>() > static_cast<std::uint64_t>(INT64_MAX)))
                return fail(key, "request field must fit a signed integer");
            const auto number = value.get<std::int64_t>();
            if (key == "priority" && (number < INT32_MIN || number > INT32_MAX))
                return fail(key, "priority exceeds int32 range");
            if (key == "pause_timeout_ms" && number < 0)
                return fail(key, "pause timeout must be nonnegative");
            result.scalars.emplace(key, number);
        } else if (number_fields.contains(key)) {
            if (!value.is_number() || !std::isfinite(value.get<double>()))
                return fail(key, "request field must be finite numeric data");
            result.scalars.emplace(key, value.get<double>());
        } else if (array_fields.contains(key)) {
            if (!value.is_array()) return fail(key, "request field must be an array");
            result.structured.emplace(key, value);
        } else if (object_fields.contains(key)) {
            if (!value.is_object()) return fail(key, "request field must be a structured object");
            result.structured.emplace(key, value);
        } else if (key == "value" || key == "payload") {
            result.structured.emplace(key, value);  // Plugin-owned data: no shape/name guessing.
        } else
            return fail(key, "undeclared AppHost request field");
    }
    return Result<CommandRequest>::Ok(std::move(result));
} catch (const std::exception& error) {
    return Result<CommandRequest>::Error(host_status(
        ErrorCode::kTypeMismatch, error.what(), "command", "Use declared command request fields."));
}

Result<Json> structured_field(const CommandRequest& object, std::string_view key,
                              std::string_view) {
    if (!object.contains(key))
        return Result<Json>::Error(host_status(ErrorCode::kFieldMissing,
                                               "structured field is missing", std::string(key),
                                               "Provide the document field."));
    return Result<Json>::Ok(object.at(key));
}
Result<core::FieldPath> field_path_value(const CommandRequest& object, std::string_view key,
                                         std::string_view) {
    return Result<core::FieldPath>::Ok(object.path(key));
}
fs::path resolve_path(const fs::path& workspace_root, const CommandRequest& object,
                      std::string_view key) {
    fs::path path = object.value(key, std::string{});
    if (!path.empty() && path.is_relative()) path = workspace_root / path;
    return path;
}

[[nodiscard]] openocean::Status host_status(openocean::ErrorCode code, std::string message,
                                            std::string field_path, std::string suggestion) {
    return openocean::Status::Error(code, std::move(message), "app_host", {}, {},
                                    std::move(field_path), std::move(suggestion));
}

[[nodiscard]] Json status_json(const openocean::Status& status) {
    return Json{
        {"code", std::string(openocean::to_string(status.code()))},
        {"message", status.message()},
        {"field_path", status.field_path()},
        {"suggestion", status.suggestion()},
    };
}

[[nodiscard]] Json diagnostic_json(const openocean::diagnostics::Diagnostic& diagnostic) {
    return Json{
        {"severity", std::string(openocean::diagnostics::to_string(diagnostic.severity))},
        {"code", diagnostic.code},
        {"message", diagnostic.message},
        {"node_id", diagnostic.node_id},
        {"pin_id", diagnostic.pin_id},
        {"field_path", diagnostic.field_path},
        {"suggestion", diagnostic.suggestion},
        {"asset_id", diagnostic.asset_id},
        {"call_site_path", diagnostic.call_site_path},
    };
}

[[nodiscard]] fs::path resolve_path(const fs::path& workspace_root, const Json& object,
                                    std::string_view key) {
    if (!object.contains(key) || !object.at(key).is_string()) return {};
    fs::path path = object.at(key).get<std::string>();
    if (path.is_relative()) path = workspace_root / path;
    return path;
}

[[nodiscard]] openocean::Status ensure_output_parent(const fs::path& path) {
    if (path.empty()) {
        return host_status(openocean::ErrorCode::kInvalidArgument, "output path is required", "out",
                           "Pass --out <result.json>.");
    }
    const auto parent = path.parent_path();
    if (parent.empty()) return openocean::Status::Ok();
    std::error_code ec;
    if (fs::exists(parent, ec)) {
        if (!fs::is_directory(parent, ec) || ec) {
            return host_status(openocean::ErrorCode::kInvalidArgument,
                               "output parent is not a directory: " + parent.string(), "out",
                               "Choose an output path whose parent is a directory.");
        }
        return openocean::Status::Ok();
    }
    fs::create_directories(parent, ec);
    if (ec) {
        return host_status(openocean::ErrorCode::kIoError,
                           "failed to create output parent: " + parent.string(), "out",
                           "Choose a writable output directory.");
    }
    return openocean::Status::Ok();
}

[[nodiscard]] Json session_json(const openocean::app::SessionSummary& session) {
    return Json{
        {"session_id", session.session_id},
        {"graph_id", session.graph_id},
        {"graph_revision", session.graph_revision},
        {"lifecycle", std::string(openocean::app::to_string(session.lifecycle))},
        {"active_run_id", session.active_run_id},
        {"last_snapshot_path", session.last_snapshot_path.string()},
    };
}

[[nodiscard]] Json plugin_entry_json(const openocean::plugin::PluginStoreEntry& entry) {
    return Json{
        {"plugin_id", entry.plugin_id},
        {"plugin_version", entry.plugin_version},
        {"abi_version", entry.abi_version},
        {"package_digest", entry.package_digest},
        {"install_root", entry.install_root.string()},
        {"generation", entry.generation},
    };
}

[[nodiscard]] Json command_failure(const std::string& command, const openocean::Status& status) {
    return Json{
        {"command", command},
        {"ok", false},
        {"status", status_json(status)},
    };
}

[[nodiscard]] Json command_success(std::string command) {
    return Json{{"command", std::move(command)}, {"ok", true}};
}

[[nodiscard]] Json interactive_failure(std::string id, std::string command,
                                       const openocean::Status& status) {
    return Json{
        {"id", std::move(id)},
        {"ok", false},
        {"command", std::move(command)},
        {"status", status_json(status)},
    };
}

[[nodiscard]] Json interactive_success(std::string id, std::string command, Json result) {
    return Json{
        {"id", std::move(id)},
        {"ok", true},
        {"command", std::move(command)},
        {"result", std::move(result)},
    };
}

[[nodiscard]] Json interactive_response(std::string id, const std::string& command,
                                        Json command_result) {
    const auto ok = command_result.value("ok", false);
    const auto result_command = command_result.value("command", command);
    if (!ok) {
        return Json{
            {"id", std::move(id)},
            {"ok", false},
            {"command", result_command},
            {"status", command_result.value("status", Json::object())},
        };
    }
    command_result.erase("ok");
    command_result.erase("command");
    return interactive_success(std::move(id), result_command, std::move(command_result));
}

[[nodiscard]] openocean::Status command_field_missing(const std::string& command,
                                                      const std::string& field) {
    return host_status(openocean::ErrorCode::kFieldMissing, command + " requires " + field,
                       "commands[]." + field, "Add the required command field.");
}

}  // namespace openocean::app_host
