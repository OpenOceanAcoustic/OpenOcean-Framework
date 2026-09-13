#include "openocean/app/openocean_engine.hpp"
#include "composite_package_service.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/command/command_runtime.hpp"
#include "openocean/hashing/hash_builder.hpp"

#include "openocean/process/process_pool.hpp"
#include "openocean/process/protocol_worker_runtime.hpp"
#include "openocean/nodes/builtin_nodes.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <deque>
#include <cmath>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace openocean::app {

namespace {

namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;

[[nodiscard]] Status app_status(ErrorCode code,
                                std::string message,
                                std::string field_path,
                                std::string suggestion) {
    return Status::Error(code,
                         std::move(message),
                         "app.openocean_engine",
                         {},
                         {},
                         std::move(field_path),
                         std::move(suggestion));
}

[[nodiscard]] bool valid_id(std::string_view id) noexcept {
    if (id.empty() || id.size() > 128U) return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char ch) {
        return std::isalnum(ch) != 0 || ch == '_' || ch == '-' || ch == '.';
    });
}

[[nodiscard]] bool running(SessionLifecycle lifecycle) noexcept {
    return lifecycle == SessionLifecycle::kRunning ||
           lifecycle == SessionLifecycle::kPausing;
}

[[nodiscard]] std::string event_type(runtime::ExecutionEvent::Type type) {
    switch (type) {
        case runtime::ExecutionEvent::Type::kTaskStarted: return "task_started";
        case runtime::ExecutionEvent::Type::kTaskCompleted: return "task_completed";
        case runtime::ExecutionEvent::Type::kTaskFailed: return "task_failed";
        case runtime::ExecutionEvent::Type::kTaskCancelled: return "task_cancelled";
        case runtime::ExecutionEvent::Type::kTaskSkippedByCache: return "task_skipped_by_cache";
        case runtime::ExecutionEvent::Type::kTaskSkippedByResume: return "task_skipped_by_resume";
        case runtime::ExecutionEvent::Type::kTaskSkippedByControl: return "task_skipped_by_control";
        case runtime::ExecutionEvent::Type::kControlOutcomeRouted: return "control_outcome_routed";
        case runtime::ExecutionEvent::Type::kGraphTerminalEntered: return "graph_terminal_entered";
        case runtime::ExecutionEvent::Type::kRunStarted: return "run_started";
        case runtime::ExecutionEvent::Type::kRunCompleted: return "run_completed";
        case runtime::ExecutionEvent::Type::kRunFailed: return "run_failed";
        case runtime::ExecutionEvent::Type::kRunCancelled: return "run_cancelled";
        case runtime::ExecutionEvent::Type::kRunPaused: return "run_paused";
    }
    return "unknown";
}

[[nodiscard]] SessionLifecycle lifecycle_from_result(const api::RunnerResult& result) noexcept {
    if (result.status == api::RunnerStatus::kSnapshotFailed || result.status == api::RunnerStatus::kTraceFailed)
        return SessionLifecycle::kFailed;
    if (result.execution.paused > 0U) return SessionLifecycle::kPaused;
    if (result.execution.cancelled > 0U) return SessionLifecycle::kCancelled;
    if (result.ok()) {
        return SessionLifecycle::kCompleted;
    }
    return SessionLifecycle::kFailed;
}

[[nodiscard]] std::string make_run_id(std::string_view session_id) {
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    return std::string(session_id) + "." + std::to_string(ticks);
}

[[nodiscard]] Status ensure_directory(const fs::path& path, std::string field_path) {
    if (path.empty()) {
        return app_status(ErrorCode::kInvalidArgument,
                          "directory path is empty",
                          std::move(field_path),
                          "Configure a writable directory.");
    }
    std::error_code ec;
    if (fs::exists(path, ec)) {
        if (!fs::is_directory(path, ec) || ec) {
            return app_status(ErrorCode::kInvalidArgument,
                              "path is not a directory: " + path.string(),
                              std::move(field_path),
                              "Choose a directory path.");
        }
        return Status::Ok();
    }
    fs::create_directories(path, ec);
    if (ec) {
        return app_status(ErrorCode::kIoError,
                          "failed to create directory: " + path.string(),
                          std::move(field_path),
                          "Choose a writable directory.");
    }
    return Status::Ok();
}

[[nodiscard]] Status ensure_parent(const fs::path& path, std::string field_path) {
    const auto parent = path.parent_path();
    if (parent.empty()) return Status::Ok();
    return ensure_directory(parent, std::move(field_path));
}

[[nodiscard]] Status write_text_atomic(const fs::path& path,
                                       const std::string& text,
                                       std::string field_path) {
    auto status = ensure_parent(path, std::move(field_path));
    if (!status.ok()) return status;

    resource::AtomicFileWriter writer(path.string());
    status = writer.open();
    if (!status.ok()) return status;
    status = writer.write(text.data(), text.size());
    if (!status.ok()) return status;
    return writer.commit();
}

[[nodiscard]] Status write_report_from_snapshot(const fs::path& snapshot_path,
                                                const fs::path& report_path) {
    if (snapshot_path.empty() || report_path.empty()) {
        return app_status(ErrorCode::kInvalidArgument,
                          "snapshot and report paths are required",
                          "report",
                          "Provide both snapshot_path and report_path.");
    }
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    if (snapshot.is_error()) return snapshot.status();

    report::HtmlReportBuilder builder;
    return write_text_atomic(report_path, builder.render(snapshot.value()), "report_path");
}

[[nodiscard]] Status append_resource_facts(
    const fs::path& snapshot_path,
    const resource::ResourceLedgerSummary& resources) {
    if (snapshot_path.empty()) return Status::Ok();
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    if (snapshot.is_error()) return snapshot.status();
    const auto& current = resources.current.observation;
    snapshot.value().attributes["resource.final.quiescent"] =
        current.quiescent() ? "true" : "false";
    snapshot.value().attributes["resource.final.active_runs"] =
        std::to_string(current.active_runs);
    snapshot.value().attributes["resource.final.active_thread_tasks"] =
        std::to_string(current.active_thread_tasks);
    snapshot.value().attributes["resource.final.active_worker_leases"] =
        std::to_string(current.active_worker_leases);
    snapshot.value().attributes["resource.final.shared_allocations"] =
        std::to_string(current.shared_allocations);
    snapshot.value().attributes["resource.final.shared_bytes"] =
        std::to_string(current.shared_bytes);
    snapshot.value().attributes["resource.final.managed_temp_directories"] =
        std::to_string(current.managed_temp_directories);
    snapshot.value().attributes["resource.peak.active_runs"] =
        std::to_string(resources.peak.active_runs);
    snapshot.value().attributes["resource.peak.active_thread_tasks"] =
        std::to_string(resources.peak.active_thread_tasks);
    snapshot.value().attributes["resource.peak.active_worker_leases"] =
        std::to_string(resources.peak.active_worker_leases);
    snapshot.value().attributes["resource.peak.shared_bytes"] =
        std::to_string(resources.peak.shared_bytes);
    return writer.write_json(snapshot.value(), snapshot_path);
}

[[nodiscard]] Status append_debug_facts(
    const fs::path& snapshot_path, const debug::DebugController& controller) {
    if (snapshot_path.empty()) return Status::Ok();
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    if (!snapshot.ok()) return snapshot.status();
    const auto status = controller.status();
    snapshot.value().attributes["debug.session_id"] = status.debug_session_id;
    snapshot.value().attributes["debug.state"] = std::string(debug::to_string(status.state));
    snapshot.value().attributes["debug.pause_reason"] =
        std::string(debug::to_string(status.pause_reason));
    snapshot.value().attributes["debug.step_mode"] = std::string(debug::to_string(status.step_mode));
    snapshot.value().attributes["debug.breakpoint_id"] = status.breakpoint_id;
    snapshot.value().attributes["debug.breakpoint_hit_count"] =
        std::to_string(status.breakpoint_hit_count);
    snapshot.value().attributes["debug.command_sequence"] =
        std::to_string(status.command_sequence);
    snapshot.value().attributes["debug.boundary.kind"] =
        std::string(debug::to_string(status.boundary.kind));
    snapshot.value().attributes["debug.boundary.asset_id"] =
        status.boundary.asset_id;
    snapshot.value().attributes["debug.boundary.call_site_path"] =
        status.boundary.call_site_path;
    snapshot.value().attributes["debug.boundary.node_id"] =
        status.boundary.node_id;
    snapshot.value().attributes["debug.boundary.interface_asset_id"] =
        status.boundary.interface_asset_id;
    snapshot.value().attributes["debug.boundary.method_id"] =
        status.boundary.method_id;
    const auto call_stack = controller.call_stack();
    snapshot.value().attributes["debug.call_stack_count"] =
        std::to_string(call_stack.size());
    for (std::size_t index = 0; index < call_stack.size(); ++index) {
        const auto prefix = "debug.call_stack." + std::to_string(index) + ".";
        snapshot.value().attributes[prefix + "frame_id"] = call_stack[index].frame_id;
        snapshot.value().attributes[prefix + "asset_id"] = call_stack[index].asset_id;
        snapshot.value().attributes[prefix + "asset_digest"] =
            call_stack[index].asset_digest;
        snapshot.value().attributes[prefix + "call_site_path"] =
            call_stack[index].call_site_path;
        snapshot.value().attributes[prefix + "current_node_id"] =
            call_stack[index].current_node_id;
    }
    const auto watches = controller.watch_values();
    snapshot.value().attributes["debug.watch_count"] = std::to_string(watches.size());
    for (std::size_t index = 0; index < watches.size(); ++index) {
        const auto prefix = "debug.watch." + std::to_string(index) + ".";
        snapshot.value().attributes[prefix + "id"] = watches[index].watch_id;
        snapshot.value().attributes[prefix + "digest"] = watches[index].digest;
        snapshot.value().attributes[prefix + "bytes"] = std::to_string(watches[index].bytes);
        snapshot.value().attributes[prefix + "truncated"] = watches[index].truncated ? "true" : "false";
    }
    return writer.write_json(snapshot.value(), snapshot_path);
}

[[nodiscard]] Status append_failure_artifact_facts(
    const fs::path& snapshot_path,
    const resource::FailureArtifactReport& report) {
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    if (snapshot.is_error()) return snapshot.status();
    snapshot.value().attributes["failure_artifacts.root"] =
        report.artifact_root.generic_string();
    snapshot.value().attributes["failure_artifacts.manifest"] =
        report.manifest_path.generic_string();
    snapshot.value().attributes["failure_artifacts.copied_files"] =
        std::to_string(report.copied_files);
    snapshot.value().attributes["failure_artifacts.skipped_files"] =
        std::to_string(report.skipped_files);
    snapshot.value().attributes["failure_artifacts.error_files"] =
        std::to_string(report.error_files);
    snapshot.value().attributes["failure_artifacts.copied_bytes"] =
        std::to_string(report.copied_bytes);
    return writer.write_json(snapshot.value(), snapshot_path);
}

[[nodiscard]] Result<blueprint::Graph> parse_graph_json(std::string_view graph_json) try {
    auto parsed = Json::parse(graph_json, nullptr, false);
    if (!parsed.is_object()) {
        return Result<blueprint::Graph>::Error(app_status(
            ErrorCode::kJsonSyntax,
            "graph JSON must be a JSON object",
            "graph_json",
            "Send a serialized Blueprint Graph object."));
    }
    if (!parsed.contains("id") && parsed.contains("graph_id")) {
        parsed["id"] = parsed.value("graph_id", std::string{});
    }
    return Result<blueprint::Graph>::Ok(blueprint::Graph::from_json(parsed.dump()));
} catch (const std::exception& error) {
    return Result<blueprint::Graph>::Error(app_status(ErrorCode::kParseError,
        error.what(), "graph_json", "Correct the malformed graph field type."));
} catch (...) {
    return Result<blueprint::Graph>::Error(app_status(ErrorCode::kParseError,
        "invalid graph input", "graph_json", "Provide a valid graph document."));
}

[[nodiscard]] Json payload_to_json(const runtime::RunContext::DataPayload& payload) {
    const auto text = std::string(payload.begin(), payload.end());
    auto parsed = Json::parse(text, nullptr, false);
    return parsed.is_discarded() ? Json::object() : parsed;
}

[[nodiscard]] std::unordered_map<std::string, runtime::RunContext::DataPayload>
runtime_payloads(const blueprint::BlueprintDocument& document) {
    std::unordered_map<std::string, runtime::RunContext::DataPayload> out;
    out.reserve(document.node_payloads.size());
    for (const auto& [node_id, payload] : document.node_payloads) {
        const auto text = payload.dump();
        out.emplace(node_id,
                    runtime::RunContext::DataPayload(text.begin(), text.end()));
    }
    return out;
}

struct ProductCompileCatalog {
    compiler::CompileOptions options;
    types::TypeRegistry types;
};

[[nodiscard]] contracts::PayloadSchema builtin_payload_schema(
    std::string schema_id,
    std::string field_id) {
    contracts::PayloadSchema schema;
    schema.schema_id = std::move(schema_id);
    schema.schema_version = "1.0.0";
    contracts::FieldSchema field;
    field.id = std::move(field_id);
    field.type = contracts::PayloadValueType::kJson;
    field.required = false;
    schema.fields.push_back(std::move(field));
    return schema;
}

[[nodiscard]] Result<contracts::PayloadSchema> payload_schema_from_file(
    const plugin::GeneratedFile& file) {
    auto raw = Json::parse(file.content, nullptr, false);
    if (!raw.is_object()) {
        return Result<contracts::PayloadSchema>::Error(app_status(
            ErrorCode::kJsonSyntax,
            "installed package schema file is invalid JSON",
            file.relative_path.generic_string(),
            "Rebuild and reinstall the package."));
    }
    if (auto canonical = raw.find("canonical_schema");
        canonical != raw.end() && canonical->is_object()) {
        raw = *canonical;
    }
    auto schema = contracts::PayloadSchema::from_json(raw.dump());
    if (schema.is_error()) {
        return Result<contracts::PayloadSchema>::Error(app_status(
            ErrorCode::kSchemaViolation,
            schema.status().message(),
            file.relative_path.generic_string(),
            "Regenerate the package interface schema."));
    }
    const auto validation = schema.value().validate();
    if (!validation.ok()) {
        return Result<contracts::PayloadSchema>::Error(app_status(
            ErrorCode::kSchemaViolation,
            validation.diagnostics.front().message,
            file.relative_path.generic_string(),
            validation.diagnostics.front().suggestion));
    }
    return schema;
}

[[nodiscard]] api::RunnerResult invalid_runner_result(std::string message,
                                                      std::string field_path) {
    api::RunnerResult result;
    result.stage = api::RunnerStage::kRequestValidation;
    result.status = api::RunnerStatus::kInvalidRequest;
    auto diagnostic = diagnostics::Diagnostic::error("OO-APP-ENGINE-REQUEST-001",
                                                    std::move(message));
    diagnostic.field_path = std::move(field_path);
    result.diagnostics.push_back(std::move(diagnostic));
    return result;
}

[[nodiscard]] process::ProcessPoolPolicy process_pool_policy(std::size_t max_workers = 1) {
    process::ProcessPoolPolicy policy;
    policy.max_workers = std::max<std::size_t>(1, max_workers);
    policy.lease_timeout = std::chrono::milliseconds{5000};
    policy.idle_ttl = std::chrono::milliseconds{1000};
    policy.max_requests_per_worker = 1;
    policy.reset_after_run = false;
    return policy;
}

[[nodiscard]] concurrency::ThreadPoolOptions thread_pool_options(
    const EngineConfig& config) {
    concurrency::ThreadPoolOptions options;
    options.num_workers = config.thread_pool_workers;
    options.num_io_workers = config.thread_pool_io_workers;
    options.thread_name_prefix = "oo-engine";
    options.enable_detailed_stats = true;
    return options;
}

[[nodiscard]] artifact::SharedArtifactBudget shared_artifact_budget(
    const EngineConfig& config) {
    artifact::SharedArtifactBudget budget;
    budget.max_total_bytes = config.shared_artifact_budget_bytes;
    budget.max_run_bytes = config.shared_artifact_budget_bytes;
    budget.max_node_bytes = config.shared_artifact_budget_bytes;
    return budget;
}

[[nodiscard]] bool contains_nul(std::string_view text) noexcept {
    return text.find('\0') != std::string_view::npos;
}

[[nodiscard]] bool unsafe_relative_path(const fs::path& path) {
    if (path.empty() || path.is_absolute()) return true;
    const auto text = path.generic_string();
    if (contains_nul(text)) return true;
    for (const auto& part : path) {
        if (part == "..") return true;
    }
    return false;
}

[[nodiscard]] std::string sanitize_id(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char raw : text) {
        const auto ch = static_cast<unsigned char>(raw);
        if (std::isalnum(ch) != 0 || ch == '_' || ch == '-' || ch == '.') {
            out.push_back(raw);
        } else {
            out.push_back('_');
        }
    }
    while (!out.empty() && out.front() == '_') out.erase(out.begin());
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? "socket" : out;
}

[[nodiscard]] std::string socket_id(std::string_view pin_id,
                                    std::string_view field_path) {
    return std::string(pin_id) + "::" + std::string(field_path);
}

[[nodiscard]] std::string node_template_id(std::string_view plugin_id,
                                           std::string_view plugin_version,
                                           std::string_view manifest_node_id) {
    if (plugin_id.empty()) return std::string(manifest_node_id);
    return std::string(plugin_id) + "@" + std::string(plugin_version) +
           "::" + std::string(manifest_node_id);
}

[[nodiscard]] std::string pin_id_for_schema(std::string_view prefix,
                                            std::size_t index,
                                            std::size_t count) {
    if (count <= 1U) return std::string(prefix);
    return std::string(prefix) + std::to_string(index + 1U);
}

[[nodiscard]] std::string default_widget_for_type(std::string_view type) {
    if (type == "float64" || type == "int64") return "number";
    if (type == "bool") return "checkbox";
    if (type == "json" || type == "array_float64" || type == "tensor_float64" ||
        type == "object" || type == "array") {
        return "json";
    }
    return "text";
}

void add_builtin_socket(BlueprintNodeTemplate& node,
                        std::string pin_id,
                        std::string field_path,
                        SocketDirection direction,
                        std::string schema_id,
                        std::string type_id,
                        std::string value_type,
                        std::string widget,
                        std::string display_name,
                        bool required = false,
                        std::vector<std::string> enum_values = {}) {
    BlueprintSocketDescriptor socket;
    socket.pin_id = std::move(pin_id);
    socket.field_path = std::move(field_path);
    socket.socket_id = socket_id(socket.pin_id, socket.field_path);
    socket.node_template_id = node.node_template_id;
    socket.direction = direction;
    socket.schema_id = std::move(schema_id);
    socket.type_id = std::move(type_id);
    socket.value_type = std::move(value_type);
    socket.widget = std::move(widget);
    socket.display_name = std::move(display_name);
    socket.required = required;
    socket.connectable = true;
    socket.enum_values = std::move(enum_values);
    socket.group = "Builtin";
    socket.importance = required ? "primary" : "normal";
    node.sockets.push_back(std::move(socket));
}

void add_exec_socket(BlueprintNodeTemplate& node,
                     std::string pin_id,
                     SocketDirection direction,
                     std::string display_name,
                     blueprint::ExecOutcomeClass outcome_class =
                         blueprint::ExecOutcomeClass::kNone,
                     bool terminal_allowed = false) {
    BlueprintSocketDescriptor socket;
    socket.socket_id = socket_id(pin_id, "exec");
    socket.node_template_id = node.node_template_id;
    socket.pin_id = std::move(pin_id);
    socket.field_path = "exec";
    socket.direction = direction;
    socket.type_id = "exec";
    socket.value_type = "exec";
    socket.required = direction == SocketDirection::kInput;
    socket.widget = "none";
    socket.group = "Flow";
    socket.display_name = std::move(display_name);
    socket.socket_kind = "exec";
    if (direction == SocketDirection::kOutput &&
        outcome_class != blueprint::ExecOutcomeClass::kNone) {
        socket.outcome_id = socket.pin_id;
        socket.outcome_class = std::string(blueprint::to_string(outcome_class));
        socket.terminal_allowed = terminal_allowed;
        if (outcome_class == blueprint::ExecOutcomeClass::kFailure) {
            socket.default_route = "graph_failed";
        } else if (terminal_allowed) {
            socket.default_route = "activation_complete";
        } else {
            socket.default_route = "explicit_connection_required";
        }
    }
    node.sockets.push_back(std::move(socket));
}

[[nodiscard]] BlueprintNodeTemplate builtin_template(std::string manifest_node_id,
                                                      std::string display_name) {
    BlueprintNodeTemplate out;
    out.node_template_id = node_template_id("openocean.builtin", "0.7.0", manifest_node_id);
    out.manifest_node_id = std::move(manifest_node_id);
    out.display_name = std::move(display_name);
    out.plugin_display_name = "OpenOcean Builtins";
    out.plugin_id = "openocean.builtin";
    out.plugin_version = "0.7.0";
    out.abi_version = "m07";
    return out;
}

[[nodiscard]] std::vector<BlueprintNodeTemplate> builtin_node_templates() {
    std::vector<BlueprintNodeTemplate> templates;
    auto add_value = [&](std::string manifest_node_id,
                         std::string display_name,
                         std::string value_type,
                         std::string widget) {
        auto node = builtin_template(std::move(manifest_node_id), std::move(display_name));
        node.activation_mode = "pure_data";
        add_builtin_socket(node,
                           "value",
                           "value",
                           SocketDirection::kOutput,
                           "BuiltinValue",
                           "builtin.value",
                           std::move(value_type),
                           std::move(widget),
                           "Value",
                           true);
        templates.push_back(std::move(node));
    };
    add_value("Builtin.Value.Number", "Number", "float64", "number");
    add_value("Builtin.Value.String", "String", "string", "text");
    add_value("Builtin.Value.Bool", "Bool", "bool", "checkbox");
    add_value("Builtin.Value.Enum", "Enum", "string", "select");
    add_value("Builtin.Value.Json", "JSON", "json", "json");
    add_value("Builtin.Value.Array", "Array", "array", "array");
    add_value("Builtin.Value.FilePath", "File Path", "string", "text");

    auto save_json = builtin_template("Builtin.Sink.SaveJson", "Save JSON");
    add_builtin_socket(save_json, "data", "value", SocketDirection::kInput,
                       "BuiltinValue", "builtin.value", "json", "json", "Data", true);
    add_builtin_socket(save_json, "summary", "summary", SocketDirection::kOutput,
                       "BuiltinSinkSummary", "builtin.sink_summary", "json", "json", "Summary", true);
    templates.push_back(std::move(save_json));

    auto save_artifact = builtin_template("Builtin.Sink.SaveArtifact", "Save Artifact");
    add_builtin_socket(save_artifact, "artifact", "value", SocketDirection::kInput,
                       "BuiltinValue", "builtin.value", "json", "json", "Artifact", true);
    add_builtin_socket(save_artifact, "summary", "summary", SocketDirection::kOutput,
                       "BuiltinSinkSummary", "builtin.sink_summary", "json", "json", "Summary", true);
    templates.push_back(std::move(save_artifact));

    auto plot = builtin_template("Builtin.Sink.PlotPreview", "Plot Preview");
    add_builtin_socket(plot, "data", "value", SocketDirection::kInput,
                       "BuiltinValue", "builtin.value", "json", "json", "Data", true);
    add_builtin_socket(plot, "summary", "summary", SocketDirection::kOutput,
                       "BuiltinSinkSummary", "builtin.sink_summary", "json", "json", "Summary", true);
    templates.push_back(std::move(plot));

    const auto add_flow = [&](std::string manifest_node_id,
                              std::string display_name,
                              blueprint::ControlNodeKind kind) -> BlueprintNodeTemplate& {
        BlueprintNodeTemplate node;
        node.node_template_id = node_template_id(
            "openocean.flow", "1", manifest_node_id);
        node.manifest_node_id = std::move(manifest_node_id);
        node.display_name = std::move(display_name);
        node.plugin_display_name = "OpenOcean Flow";
        node.plugin_id = "openocean.flow";
        node.plugin_version = "1";
        node.abi_version = "pbe04-context-v1";
        node.category = "flow";
        node.node_role = "flow";
        node.activation_mode = "exec_action";
        node.flow_node_kind = std::string(blueprint::to_string(kind));
        templates.push_back(std::move(node));
        return templates.back();
    };

    auto& flow_entry = add_flow("Flow.Entry", "Entry", blueprint::ControlNodeKind::kEntry);
    add_exec_socket(flow_entry, "out", SocketDirection::kOutput, "Out");

    auto& flow_branch = add_flow("Flow.Branch", "Branch", blueprint::ControlNodeKind::kIf);
    add_exec_socket(flow_branch, "in", SocketDirection::kInput, "In");
    add_builtin_socket(flow_branch, "condition", "value", SocketDirection::kInput,
                       "openocean.flow.bool.v1", "bool", "bool", "checkbox",
                       "Condition", true);
    add_exec_socket(flow_branch, "then", SocketDirection::kOutput, "Then");
    add_exec_socket(flow_branch, "else", SocketDirection::kOutput, "Else");

    auto& flow_sequence = add_flow(
        "Flow.Sequence", "Sequence", blueprint::ControlNodeKind::kSequence);
    add_exec_socket(flow_sequence, "in", SocketDirection::kInput, "In");
    add_exec_socket(flow_sequence, "01", SocketDirection::kOutput, "Then 1");
    add_exec_socket(flow_sequence, "02", SocketDirection::kOutput, "Then 2");
    add_exec_socket(flow_sequence, "03", SocketDirection::kOutput, "Then 3");

    auto& flow_foreach = add_flow(
        "Flow.ForEach", "For Each", blueprint::ControlNodeKind::kForEach);
    add_exec_socket(flow_foreach, "in", SocketDirection::kInput, "In");
    add_exec_socket(flow_foreach, "continue", SocketDirection::kInput, "Continue");
    add_exec_socket(flow_foreach, "break", SocketDirection::kInput, "Break");
    add_builtin_socket(flow_foreach, "items", "value", SocketDirection::kInput,
                       "openocean.flow.array.v1", "json", "array", "array",
                       "Items", true);
    add_exec_socket(flow_foreach, "body", SocketDirection::kOutput, "Body");
    add_exec_socket(flow_foreach, "completed", SocketDirection::kOutput, "Completed");
    add_builtin_socket(flow_foreach, "item", "value", SocketDirection::kOutput,
                       "openocean.flow.item.v1", "json", "json", "json", "Item", true);
    add_builtin_socket(flow_foreach, "index", "value", SocketDirection::kOutput,
                       "openocean.flow.index.v1", "int64", "int64", "number", "Index", true);

    auto& flow_while = add_flow("Flow.While", "While", blueprint::ControlNodeKind::kWhile);
    add_exec_socket(flow_while, "in", SocketDirection::kInput, "In");
    add_exec_socket(flow_while, "continue", SocketDirection::kInput, "Continue");
    add_exec_socket(flow_while, "break", SocketDirection::kInput, "Break");
    add_builtin_socket(flow_while, "condition", "value", SocketDirection::kInput,
                       "openocean.flow.bool.v1", "bool", "bool", "checkbox",
                       "Condition", true);
    add_exec_socket(flow_while, "body", SocketDirection::kOutput, "Body");
    add_exec_socket(flow_while, "completed", SocketDirection::kOutput, "Completed");

    auto& flow_continue = add_flow(
        "Flow.Continue", "Continue", blueprint::ControlNodeKind::kContinue);
    add_exec_socket(flow_continue, "in", SocketDirection::kInput, "In");
    add_exec_socket(flow_continue, "out", SocketDirection::kOutput, "Out");

    auto& flow_break = add_flow("Flow.Break", "Break", blueprint::ControlNodeKind::kBreak);
    add_exec_socket(flow_break, "in", SocketDirection::kInput, "In");
    add_exec_socket(flow_break, "out", SocketDirection::kOutput, "Out");

    auto& flow_phi = add_flow("Flow.Phi", "Phi", blueprint::ControlNodeKind::kPhi);
    add_exec_socket(flow_phi, "then_exec", SocketDirection::kInput, "Then");
    add_exec_socket(flow_phi, "else_exec", SocketDirection::kInput, "Else");
    add_builtin_socket(flow_phi, "then_value", "value", SocketDirection::kInput,
                       "openocean.flow.value.v1", "json", "json", "json",
                       "Then Value", false);
    add_builtin_socket(flow_phi, "else_value", "value", SocketDirection::kInput,
                       "openocean.flow.value.v1", "json", "json", "json",
                       "Else Value", false);
    add_exec_socket(flow_phi, "out", SocketDirection::kOutput, "Out");
    add_builtin_socket(flow_phi, "value", "value", SocketDirection::kOutput,
                       "openocean.flow.value.v1", "json", "json", "json", "Value", true);

    auto& flow_return = add_flow(
        "Flow.Return", "Return", blueprint::ControlNodeKind::kReturn);
    add_exec_socket(flow_return, "in", SocketDirection::kInput, "In");

    const auto add_language = [&](std::string manifest_node_id,
                                  std::string display_name,
                                  std::string language_kind) {
        BlueprintNodeTemplate node;
        node.node_template_id = node_template_id(
            "openocean.language", "1", manifest_node_id);
        node.manifest_node_id = std::move(manifest_node_id);
        node.display_name = std::move(display_name);
        node.plugin_display_name = "OpenOcean Blueprint Language";
        node.plugin_id = "openocean.language";
        node.plugin_version = "1";
        node.abi_version = "pbe05";
        node.language_node_kind = std::move(language_kind);
        templates.push_back(std::move(node));
    };
    add_language("Language.Entry", "Entry", "entry");
    add_language("Language.Return", "Return", "return");
    add_language("Language.Call", "Call Function", "call");
    add_language("Language.InterfaceCall", "Call Interface", "interface_call");
    add_language("Language.EventEntry", "Event Entry", "event_entry");
    add_language("Language.EventEmit", "Emit Event", "event_emit");
    add_language("Language.StateRead", "Read State", "state_read");
    add_language("Language.StateWrite", "Write State", "state_write");
    return templates;
}

[[nodiscard]] std::vector<std::string> string_array(const Json& value) {
    std::vector<std::string> out;
    if (!value.is_array()) return out;
    for (const auto& item : value) {
        if (item.is_string()) out.push_back(item.get<std::string>());
    }
    return out;
}

[[nodiscard]] BlueprintSocketDescriptor socket_from_field_json(
    const Json& field,
    const BlueprintNodeTemplate& node,
    std::string pin_id,
    SocketDirection direction,
    std::string schema_id,
    std::string type_id) {
    BlueprintSocketDescriptor out;
    out.node_template_id = node.node_template_id;
    out.pin_id = std::move(pin_id);
    out.field_path = field.value("id", std::string{});
    out.socket_id = socket_id(out.pin_id, out.field_path);
    out.direction = direction;
    out.schema_id = std::move(schema_id);
    out.type_id = std::move(type_id);
    out.value_type = field.value("type", std::string{"unknown"});
    out.unit = field.value("unit", std::string{});
    out.shape = field.value("shape", std::vector<int>{});
    out.semantic_tags = string_array(field.value("semantic_tags", Json::array()));
    out.required = field.value("required", false);
    out.default_value = field.value("default_value", std::string{});
    out.enum_values = string_array(field.value("enum_values", Json::array()));
    out.display_name = field.value("display_name", out.field_path);
    out.description = field.value("description", std::string{});
    if (auto editor = field.find("editor"); editor != field.end() && editor->is_object()) {
        out.widget = editor->value("widget", default_widget_for_type(out.value_type));
        out.group = editor->value("group", std::string{"General"});
        out.importance = editor->value("importance", std::string{});
        out.connectable = editor->value("connectable", true);
        if (out.display_name.empty()) out.display_name = editor->value("display_name", out.field_path);
    } else {
        out.widget = default_widget_for_type(out.value_type);
        out.group = "General";
        out.importance.clear();
        out.connectable = true;
    }
    if (out.importance.empty()) {
        out.importance = out.required ? "primary" : "normal";
    }
    return out;
}

[[nodiscard]] std::unordered_map<std::string, std::vector<Json>> payload_fields_by_schema(
    const plugin::ApkgPackage& package) {
    std::unordered_map<std::string, std::vector<Json>> fields_by_schema;
    for (const auto& file : package.files) {
        const auto json = Json::parse(file.content, nullptr, false);
        if (!json.is_object()) continue;
        const auto schema_id = json.value("schema_id", std::string{});
        if (schema_id.empty()) continue;
        if (auto fields = json.find("fields"); fields != json.end() && fields->is_array()) {
            fields_by_schema[schema_id] = fields->get<std::vector<Json>>();
            continue;
        }
        if (auto canonical = json.find("canonical_schema");
            canonical != json.end() && canonical->is_object()) {
            if (auto fields = canonical->find("fields"); fields != canonical->end() && fields->is_array()) {
                fields_by_schema.emplace(schema_id, fields->get<std::vector<Json>>());
            }
        }
    }
    return fields_by_schema;
}

void append_plugin_templates(const plugin::ApkgPackage& package,
                             std::vector<BlueprintNodeTemplate>& out) {
    const auto fields_by_schema = payload_fields_by_schema(package);
    std::unordered_map<std::string, plugin::PackageNodeContract> package_nodes;
    std::string package_execution_kind = "unknown";
    for (const auto& file : package.files) {
        if (file.relative_path.generic_string() != "package-spec.json") continue;
        auto spec = plugin::plugin_package_spec_from_json(file.content);
        if (spec.is_error()) continue;
        package_execution_kind = std::string(plugin::to_string(spec.value().execution.kind));
        for (const auto& contract : spec.value().nodes) {
            package_nodes.emplace(contract.node_id, contract);
        }
        break;
    }
    for (const auto& manifest_node : package.manifest.nodes) {
        BlueprintNodeTemplate node;
        node.node_template_id = node_template_id(package.manifest.plugin_id,
                                                package.manifest.version,
                                                manifest_node.id);
        node.manifest_node_id = manifest_node.id;
        node.display_name = manifest_node.display_name;
        node.plugin_display_name = package.manifest.name.empty()
                                       ? package.manifest.plugin_id
                                       : package.manifest.name;
        node.plugin_id = package.manifest.plugin_id;
        node.plugin_version = package.manifest.version;
        node.abi_version = package.manifest.abi_version;
        node.package_execution_kind = package_execution_kind;
        if (const auto contract = package_nodes.find(manifest_node.id);
            contract != package_nodes.end()) {
            node.node_role = std::string(plugin::to_string(contract->second.role));
            node.activation_mode =
                std::string(plugin::to_string(contract->second.activation_mode));
            node.category = node.node_role == "sink" || node.node_role == "visualization"
                                ? "output" : node.node_role;
            if (contract->second.adapter.has_value()) {
                const auto& adapter = *contract->second.adapter;
                node.adapter_source_schema_id = adapter.source_schema_id;
                node.adapter_target_schema_id = adapter.target_schema_id;
                node.adapter_lossless = adapter.lossless;
                node.adapter_deterministic = adapter.deterministic;
                node.adapter_stateful = adapter.stateful;
                node.adapter_streaming = adapter.streaming;
            }
        }

        for (std::size_t i = 0; i < manifest_node.input_schemas.size(); ++i) {
            const auto& schema_id = manifest_node.input_schemas[i];
            const auto pin_id = pin_id_for_schema("input", i, manifest_node.input_schemas.size());
            const auto fields_it = fields_by_schema.find(schema_id);
            if (fields_it == fields_by_schema.end()) continue;
            for (const auto& field : fields_it->second) {
                auto socket = socket_from_field_json(field,
                                                     node,
                                                     pin_id,
                                                     SocketDirection::kInput,
                                                     schema_id,
                                                     schema_id + ".payload");
                if (!socket.field_path.empty()) node.sockets.push_back(std::move(socket));
            }
        }
        for (std::size_t i = 0; i < manifest_node.output_schemas.size(); ++i) {
            const auto& schema_id = manifest_node.output_schemas[i];
            const auto pin_id = pin_id_for_schema("output", i, manifest_node.output_schemas.size());
            const auto fields_it = fields_by_schema.find(schema_id);
            if (fields_it == fields_by_schema.end()) continue;
            for (const auto& field : fields_it->second) {
                auto socket = socket_from_field_json(field,
                                                     node,
                                                     pin_id,
                                                     SocketDirection::kOutput,
                                                     schema_id,
                                                     schema_id + ".payload");
                if (!socket.field_path.empty()) node.sockets.push_back(std::move(socket));
            }
        }
        if (node.activation_mode == "exec_action") {
            add_exec_socket(node, "in", SocketDirection::kInput, "In");
            const auto contract = package_nodes.find(manifest_node.id);
            if (contract != package_nodes.end()) {
                for (const auto& outcome : contract->second.exec_outcomes) {
                    add_exec_socket(node, outcome.outcome_id, SocketDirection::kOutput,
                                    outcome.display_name, outcome.outcome_class,
                                    outcome.terminal_allowed);
                }
            }
        }
        out.push_back(std::move(node));
    }
}

[[nodiscard]] bool template_matches_node(const BlueprintNodeTemplate& templ,
                                         const blueprint::Node& node) {
    if (templ.manifest_node_id != node.manifest_node_id) return false;
    if (!node.plugin_id.empty() && templ.plugin_id != node.plugin_id) return false;
    if (!node.plugin_version.empty() && templ.plugin_version != node.plugin_version) return false;
    return true;
}

[[nodiscard]] const BlueprintSocketDescriptor* find_socket(
    const std::vector<BlueprintNodeTemplate>& templates,
    const blueprint::Node& node,
    std::string_view pin_id,
    std::string_view field_path,
    SocketDirection direction) {
    for (const auto& templ : templates) {
        if (!template_matches_node(templ, node)) continue;
        for (const auto& socket : templ.sockets) {
            if (socket.pin_id == pin_id &&
                socket.field_path == field_path &&
                socket.direction == direction) {
                return &socket;
            }
        }
    }
    return nullptr;
}

[[nodiscard]] std::string unique_node_id(const blueprint::Graph& graph,
                                         std::string base) {
    base = sanitize_id(base);
    if (graph.find_node(base) == nullptr) return base;
    for (std::size_t i = 2; i < 1000; ++i) {
        const auto candidate = base + "-" + std::to_string(i);
        if (graph.find_node(candidate) == nullptr) return candidate;
    }
    return base + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
}

[[nodiscard]] std::string unique_edge_id(const blueprint::Graph& graph,
                                         std::string base) {
    base = sanitize_id(base);
    if (graph.find_edge(base) == nullptr) return base;
    for (std::size_t i = 2; i < 1000; ++i) {
        const auto candidate = base + "-" + std::to_string(i);
        if (graph.find_edge(candidate) == nullptr) return candidate;
    }
    return base + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
}

[[nodiscard]] blueprint::Pin graph_pin(std::string id,
                                       blueprint::PinDirection direction,
                                       std::string schema_id,
                                       std::string type_id,
                                       blueprint::PinKind kind = blueprint::PinKind::kData) {
    blueprint::Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = direction;
    pin.kind = kind;
    pin.schema_id = std::move(schema_id);
    pin.type_id = std::move(type_id);
    pin.contract_version = 1;
    return pin;
}

[[nodiscard]] blueprint::Node make_value_control_node(std::string node_id,
                                                      std::string manifest_node_id,
                                                      std::string display_name,
                                                      double x,
                                                      double y) {
    blueprint::Node node;
    node.id = std::move(node_id);
    node.manifest_node_id = std::move(manifest_node_id);
    node.display_name = std::move(display_name);
    node.plugin_id = "openocean.builtin";
    node.plugin_version = "0.7.0";
    node.abi_version = "m07";
    node.contract_version = 1;
    node.activation_mode = blueprint::NodeActivationMode::kPureData;
    node.outputs.push_back(graph_pin("value",
                                     blueprint::PinDirection::kOutput,
                                     "BuiltinValue",
                                     "builtin.value"));
    node.metadata.position_x = x;
    node.metadata.position_y = y;
    return node;
}

[[nodiscard]] std::string manifest_node_for_sink_kind(SocketSinkKind kind);
[[nodiscard]] std::string input_pin_for_sink_kind(SocketSinkKind kind);

[[nodiscard]] blueprint::Node make_sink_node(std::string node_id,
                                             SocketSinkKind kind,
                                             double x,
                                             double y) {
    blueprint::Node node;
    node.id = std::move(node_id);
    node.manifest_node_id = manifest_node_for_sink_kind(kind);
    node.display_name = kind == SocketSinkKind::kSaveArtifact
        ? "Save Artifact"
        : kind == SocketSinkKind::kPlotPreview ? "Plot Preview" : "Save JSON";
    node.plugin_id = "openocean.builtin";
    node.plugin_version = "0.7.0";
    node.abi_version = "m07";
    node.contract_version = 1;
    node.activation_mode = blueprint::NodeActivationMode::kExecAction;
    node.inputs.push_back(graph_pin(input_pin_for_sink_kind(kind),
                                    blueprint::PinDirection::kInput,
                                    "BuiltinValue",
                                    "builtin.value"));
    node.outputs.push_back(graph_pin("summary",
                                     blueprint::PinDirection::kOutput,
                                     "BuiltinSinkSummary",
                                     "builtin.sink_summary"));
    node.metadata.position_x = x;
    node.metadata.position_y = y;
    return node;
}

[[nodiscard]] blueprint::Edge make_field_binding_edge(std::string edge_id,
                                                      std::string source_node_id,
                                                      std::string source_pin_id,
                                                      std::string target_node_id,
                                                      std::string target_pin_id,
                                                      std::string source_field,
                                                      std::string target_field) {
    blueprint::Edge edge;
    edge.id = std::move(edge_id);
    edge.from_node_id = std::move(source_node_id);
    edge.from_pin_id = std::move(source_pin_id);
    edge.to_node_id = std::move(target_node_id);
    edge.to_pin_id = std::move(target_pin_id);
    edge.kind = blueprint::EdgeKind::kData;
    contracts::FieldBinding binding;
    binding.target_field = std::move(target_field);
    binding.source = contracts::BindingSource::upstream_field(edge.from_node_id,
                                                              std::move(source_field));
    edge.field_bindings.push_back(std::move(binding));
    return edge;
}

[[nodiscard]] Json parse_json_or_string(std::string_view text) {
    if (text.empty()) return nullptr;
    auto parsed = Json::parse(text, nullptr, false);
    if (!parsed.is_discarded()) return parsed;
    return std::string(text);
}

[[nodiscard]] SocketValueKind infer_value_kind(const BlueprintSocketDescriptor& socket) {
    if (!socket.enum_values.empty() || socket.widget == "select") return SocketValueKind::kEnum;
    if (socket.widget == "checkbox" || socket.value_type == "bool") return SocketValueKind::kBool;
    if (socket.widget == "number" || socket.value_type == "float64" || socket.value_type == "int64") {
        return SocketValueKind::kNumber;
    }
    if (socket.widget == "array" || socket.value_type.find("array") != std::string::npos ||
        socket.value_type.find("tensor") != std::string::npos) {
        return SocketValueKind::kArray;
    }
    if (socket.widget == "json" || socket.widget == "object" || socket.value_type == "json") {
        return SocketValueKind::kJson;
    }
    const auto field = socket.field_path;
    if (socket.widget == "file" || field.find("path") != std::string::npos ||
        field.find("Path") != std::string::npos) {
        return SocketValueKind::kFilePath;
    }
    return SocketValueKind::kString;
}

[[nodiscard]] bool value_kind_compatible(SocketValueKind kind,
                                         const BlueprintSocketDescriptor& socket) {
    const auto inferred = infer_value_kind(socket);
    if (kind == SocketValueKind::kAuto) return true;
    if (kind == inferred) return true;
    if (kind == SocketValueKind::kString && socket.value_type == "string") return true;
    if (kind == SocketValueKind::kJson && (socket.value_type == "json" || socket.widget == "object")) return true;
    return false;
}

[[nodiscard]] std::string manifest_node_for_value_kind(SocketValueKind kind) {
    switch (kind) {
        case SocketValueKind::kNumber: return "Builtin.Value.Number";
        case SocketValueKind::kString: return "Builtin.Value.String";
        case SocketValueKind::kBool: return "Builtin.Value.Bool";
        case SocketValueKind::kEnum: return "Builtin.Value.Enum";
        case SocketValueKind::kJson: return "Builtin.Value.Json";
        case SocketValueKind::kArray: return "Builtin.Value.Array";
        case SocketValueKind::kFilePath: return "Builtin.Value.FilePath";
        case SocketValueKind::kAuto: return "Builtin.Value.Json";
    }
    return "Builtin.Value.Json";
}

[[nodiscard]] Json default_value_for_kind(SocketValueKind kind,
                                          const BlueprintSocketDescriptor& socket,
                                          std::string_view override_json) {
    if (!override_json.empty()) return parse_json_or_string(override_json);
    if (!socket.default_value.empty()) return parse_json_or_string(socket.default_value);
    switch (kind) {
        case SocketValueKind::kNumber: return 0.0;
        case SocketValueKind::kString: return "";
        case SocketValueKind::kBool: return false;
        case SocketValueKind::kEnum: return socket.enum_values.empty() ? "" : socket.enum_values.front();
        case SocketValueKind::kJson: return Json::object();
        case SocketValueKind::kArray: return Json::array();
        case SocketValueKind::kFilePath: return "";
        case SocketValueKind::kAuto: return Json::object();
    }
    return nullptr;
}

[[nodiscard]] Status validate_control_value(SocketValueKind kind,
                                            const Json& value,
                                            const BlueprintSocketDescriptor& socket) {
    if (kind == SocketValueKind::kNumber) {
        if (!value.is_number()) {
            return app_status(ErrorCode::kTypeMismatch,
                              "socket control value must be numeric",
                              "value",
                              "Use a finite number for Number controls.");
        }
        const auto number = value.get<double>();
        if (!std::isfinite(number)) {
            return app_status(ErrorCode::kInvalidArgument,
                              "socket control value must be finite",
                              "value",
                              "Reject NaN and Infinity before creating the control.");
        }
    }
    if (kind == SocketValueKind::kBool && !value.is_boolean()) {
        return app_status(ErrorCode::kTypeMismatch,
                          "socket control value must be boolean",
                          "value",
                          "Use true or false for Bool controls.");
    }
    if ((kind == SocketValueKind::kString || kind == SocketValueKind::kFilePath ||
         kind == SocketValueKind::kEnum) && !value.is_string()) {
        return app_status(ErrorCode::kTypeMismatch,
                          "socket control value must be a string",
                          "value",
                          "Use a JSON string for String, Enum, or FilePath controls.");
    }
    if (kind == SocketValueKind::kEnum && !socket.enum_values.empty()) {
        const auto selected = value.get<std::string>();
        if (std::find(socket.enum_values.begin(), socket.enum_values.end(), selected) ==
            socket.enum_values.end()) {
            return app_status(ErrorCode::kInvalidArgument,
                              "socket enum value is not in enum_values",
                              "value",
                              "Choose one declared enum option from the plugin schema.");
        }
    }
    if (kind == SocketValueKind::kArray && !value.is_array()) {
        return app_status(ErrorCode::kTypeMismatch,
                          "socket control value must be an array",
                          "value",
                          "Use a JSON array for Array controls.");
    }
    return Status::Ok();
}

[[nodiscard]] bool artifact_like(const BlueprintSocketDescriptor& socket) {
    const auto text = socket.field_path + " " + socket.value_type + " " + socket.schema_id;
    return text.find("artifact") != std::string::npos ||
           text.find("Artifact") != std::string::npos;
}

[[nodiscard]] Status validate_sink_kind(SocketSinkKind kind,
                                        const BlueprintSocketDescriptor& socket) {
    if (kind == SocketSinkKind::kSaveArtifact && !artifact_like(socket)) {
        return app_status(ErrorCode::kTypeMismatch,
                          "SaveArtifact sink requires an artifact-like source socket",
                          "sink_kind",
                          "Use SaveJson or PlotPreview for ordinary JSON fields.");
    }
    if (kind == SocketSinkKind::kSaveJson && artifact_like(socket)) {
        return app_status(ErrorCode::kTypeMismatch,
                          "SaveJson sink should not receive artifact descriptors",
                          "sink_kind",
                          "Use SaveArtifact for artifact descriptor sockets.");
    }
    return Status::Ok();
}

[[nodiscard]] std::string manifest_node_for_sink_kind(SocketSinkKind kind) {
    switch (kind) {
        case SocketSinkKind::kSaveJson: return "Builtin.Sink.SaveJson";
        case SocketSinkKind::kSaveArtifact: return "Builtin.Sink.SaveArtifact";
        case SocketSinkKind::kPlotPreview: return "Builtin.Sink.PlotPreview";
    }
    return "Builtin.Sink.SaveJson";
}

[[nodiscard]] std::string input_pin_for_sink_kind(SocketSinkKind kind) {
    return kind == SocketSinkKind::kSaveArtifact ? "artifact" : "data";
}

[[nodiscard]] std::string default_sink_path(const BlueprintSocketDescriptor& socket,
                                           SocketSinkKind kind) {
    const auto base = sanitize_id(socket.field_path);
    switch (kind) {
        case SocketSinkKind::kSaveJson: return base + ".json";
        case SocketSinkKind::kSaveArtifact: return base + ".artifact.json";
        case SocketSinkKind::kPlotPreview: return base + ".preview.json";
    }
    return base + ".json";
}

[[nodiscard]] bool target_field_already_bound(const blueprint::Graph& graph,
                                              std::string_view target_node_id,
                                              std::string_view target_pin_id,
                                              std::string_view target_field) {
    for (const auto& edge : graph.edges) {
        if (edge.to_node_id != target_node_id || edge.to_pin_id != target_pin_id) continue;
        for (const auto& binding : edge.field_bindings) {
            if (binding.target_field == target_field) return true;
        }
    }
    return false;
}

[[nodiscard]] bool whole_value_pin_connected(const blueprint::Graph& graph,
                                             std::string_view target_node_id,
                                             std::string_view target_pin_id,
                                             std::string_view target_field) {
    if (target_field != "value") return false;
    return std::any_of(graph.edges.begin(), graph.edges.end(), [&](const blueprint::Edge& edge) {
        return edge.to_node_id == target_node_id &&
               edge.to_pin_id == target_pin_id &&
               edge.field_bindings.empty();
    });
}

[[nodiscard]] bool read_json_path_exists(const Json& object, std::string_view path) {
    if (!object.is_object() || path.empty()) return false;
    const Json* cursor = &object;
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto end = path.find('.', start);
        const auto part = std::string(path.substr(start, end == std::string_view::npos ? path.size() - start : end - start));
        if (part.empty() || !cursor->is_object()) return false;
        const auto it = cursor->find(part);
        if (it == cursor->end()) return false;
        if (end == std::string_view::npos) return true;
        cursor = &(*it);
        start = end + 1U;
    }
    return false;
}

[[nodiscard]] Status write_json_path(Json& object,
                                     std::string_view path,
                                     Json value) {
    if (!object.is_object() || path.empty()) {
        return app_status(ErrorCode::kInvalidArgument,
                          "field path requires an object and a non-empty path",
                          "field_path",
                          "Use a dot-separated plugin field path.");
    }
    Json* cursor = &object;
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto end = path.find('.', start);
        const auto part = std::string(path.substr(
            start, end == std::string_view::npos ? path.size() - start : end - start));
        if (part.empty()) {
            return app_status(ErrorCode::kInvalidArgument,
                              "field path contains an empty segment",
                              "field_path",
                              "Use non-empty dot-separated field names.");
        }
        if (end == std::string_view::npos) {
            (*cursor)[part] = std::move(value);
            return Status::Ok();
        }
        auto& next = (*cursor)[part];
        if (next.is_null()) next = Json::object();
        if (!next.is_object()) {
            return app_status(ErrorCode::kTypeMismatch,
                              "field path traverses a non-object value",
                              "field_path",
                              "Use a valid leaf path from the plugin schema.");
        }
        cursor = &next;
        start = end + 1U;
    }
    return Status::Ok();
}

}  // namespace

std::string_view to_string(SessionLifecycle lifecycle) noexcept {
    switch (lifecycle) {
        case SessionLifecycle::kIdle: return "idle";
        case SessionLifecycle::kRunning: return "running";
        case SessionLifecycle::kPausing: return "pausing";
        case SessionLifecycle::kPaused: return "paused";
        case SessionLifecycle::kCompleted: return "completed";
        case SessionLifecycle::kFailed: return "failed";
        case SessionLifecycle::kCancelled: return "cancelled";
    }
    return "idle";
}

std::string_view to_string(SocketDirection direction) noexcept {
    switch (direction) {
        case SocketDirection::kInput: return "input";
        case SocketDirection::kOutput: return "output";
    }
    return "input";
}

std::string_view to_string(SocketValueKind kind) noexcept {
    switch (kind) {
        case SocketValueKind::kAuto: return "auto";
        case SocketValueKind::kNumber: return "number";
        case SocketValueKind::kString: return "string";
        case SocketValueKind::kBool: return "bool";
        case SocketValueKind::kEnum: return "enum";
        case SocketValueKind::kJson: return "json";
        case SocketValueKind::kArray: return "array";
        case SocketValueKind::kFilePath: return "file_path";
    }
    return "auto";
}

std::string_view to_string(SocketSinkKind kind) noexcept {
    switch (kind) {
        case SocketSinkKind::kSaveJson: return "save_json";
        case SocketSinkKind::kSaveArtifact: return "save_artifact";
        case SocketSinkKind::kPlotPreview: return "plot_preview";
    }
    return "save_json";
}

Result<SocketValueKind> socket_value_kind_from_string(std::string_view text) noexcept {
    if (text == "auto") return Result<SocketValueKind>::Ok(SocketValueKind::kAuto);
    if (text == "number") return Result<SocketValueKind>::Ok(SocketValueKind::kNumber);
    if (text == "string") return Result<SocketValueKind>::Ok(SocketValueKind::kString);
    if (text == "bool") return Result<SocketValueKind>::Ok(SocketValueKind::kBool);
    if (text == "enum") return Result<SocketValueKind>::Ok(SocketValueKind::kEnum);
    if (text == "json") return Result<SocketValueKind>::Ok(SocketValueKind::kJson);
    if (text == "array") return Result<SocketValueKind>::Ok(SocketValueKind::kArray);
    if (text == "file_path" || text == "filepath") return Result<SocketValueKind>::Ok(SocketValueKind::kFilePath);
    return Result<SocketValueKind>::Error(app_status(ErrorCode::kInvalidArgument,
        "unknown socket control kind", "control_kind", "Choose a declared control kind or auto."));
}

Result<SocketSinkKind> socket_sink_kind_from_string(std::string_view text) noexcept {
    if (text == "save_json") return Result<SocketSinkKind>::Ok(SocketSinkKind::kSaveJson);
    if (text == "save_artifact") return Result<SocketSinkKind>::Ok(SocketSinkKind::kSaveArtifact);
    if (text == "plot_preview") return Result<SocketSinkKind>::Ok(SocketSinkKind::kPlotPreview);
    return Result<SocketSinkKind>::Error(app_status(ErrorCode::kInvalidArgument,
        "unknown socket sink kind", "sink_kind", "Choose save_json, save_artifact or plot_preview."));
}

struct OpenOceanEngine::Impl {
    struct ProjectBinding {
        std::string project_id;
        project::AssetId asset_id;
        std::uint64_t loaded_revision = 0;
        std::string loaded_digest;
    };

    struct SessionState {
        SessionSummary summary;
        blueprint::BlueprintDocument document;
        std::optional<ProjectBinding> project_binding;
        bool transaction_in_progress = false;
    };

    struct ProjectHandle {
        explicit ProjectHandle(project::ProjectWorkspace value)
            : workspace(std::move(value)), last_autosave_at(std::chrono::steady_clock::now()) {}
        mutable std::mutex mutex;
        project::ProjectWorkspace workspace;
        std::chrono::steady_clock::time_point last_autosave_at;
        std::size_t transactions_since_autosave = 0;
        bool autosave_healthy = true;
        std::string autosave_error;
    };

    struct RunResourceBundle {
        explicit RunResourceBundle(const EngineConfig& config,
                                   concurrency::ThreadPool& engine_threads,
                                   std::shared_ptr<artifact::SharedArtifactBudgetLedger> artifact_budget,
                                   std::shared_ptr<process::ProcessWorkerBudget> worker_budget)
            : thread_pool(engine_threads)
            , process_pool(process_pool_policy(config.process_max_workers), std::move(worker_budget))
            , shared_artifacts(shared_artifact_budget(config), 1, std::move(artifact_budget)) {}

        concurrency::ThreadPool& thread_pool;
        process::ProcessPoolManager process_pool;
        artifact::SharedArtifactStore shared_artifacts;
        resource::ResourceManager temp_resources;
    };

    struct PreparedComposite {
        std::string node_id;
        plugin::ResolvedCompositePackage package;
    };

    struct RunRecord {
        EngineRunStatus status;
        std::shared_ptr<runtime::RunControl> control;
        std::deque<EngineEvent> events;
        std::uint64_t next_sequence = 1;
        std::uint64_t dropped_events = 0;
        std::thread worker;
        std::shared_ptr<RunResourceBundle> resources;
        std::shared_ptr<simulation::SimulationEventControl> simulation_control;
        std::shared_ptr<debug::DebugController> debug_controller;
    };

    static EngineConfig bounded_config(EngineConfig value) {
        value.max_concurrent_runs = value.max_concurrent_runs == 0 ? kMaxActiveRuns :
            std::min(value.max_concurrent_runs, kMaxActiveRuns);
        value.process_max_workers = value.process_max_workers == 0 ? kMaxManagedWorkers :
            std::min(value.process_max_workers, kMaxManagedWorkers);
        value.shared_artifact_budget_bytes = value.shared_artifact_budget_bytes == 0 ?
            kMaxSharedArtifactBytes : std::min(value.shared_artifact_budget_bytes, kMaxSharedArtifactBytes);
        return value;
    }

    explicit Impl(EngineConfig value)
        : config(bounded_config(std::move(value)))
        , engine_threads(thread_pool_options(config))
        , artifact_budget(std::make_shared<artifact::SharedArtifactBudgetLedger>(
              config.shared_artifact_budget_bytes))
        , worker_budget(std::make_shared<process::ProcessWorkerBudget>(config.process_max_workers)) {
        if (config.cache_root.empty()) config.cache_root = config.workspace_root / "cache";
        if (config.snapshot_root.empty()) config.snapshot_root = config.workspace_root / "snapshots";
        if (config.report_root.empty()) config.report_root = config.workspace_root / "reports";
        if (config.trace_root.empty()) config.trace_root = config.workspace_root / "traces";
        if (config.process_pool_root.empty()) {
            config.process_pool_root = config.workspace_root / "process_pool";
        }
        if (config.export_root.empty()) config.export_root = config.workspace_root / "exports";
        if (config.max_concurrent_runs == 0U) config.max_concurrent_runs = 4;
        if (config.event_ring_capacity == 0U) config.event_ring_capacity = 1;
    }

    void maybe_autosave_locked(ProjectHandle& handle,
                               const std::vector<project::AssetId>& affected_assets) {
        ++handle.transactions_since_autosave;
        const auto now = std::chrono::steady_clock::now();
        const bool count_due = config.project_autosave_transaction_threshold != 0U &&
            handle.transactions_since_autosave >= config.project_autosave_transaction_threshold;
        const bool time_due = config.project_autosave_interval.count() >= 0 &&
            now - handle.last_autosave_at >= config.project_autosave_interval;
        if (!count_due && !time_due) return;

        std::set<project::AssetId> unique_assets(affected_assets.begin(), affected_assets.end());
        for (const auto& asset_id : unique_assets) {
            auto active = handle.workspace.load_working_asset(asset_id);
            if (active.is_error()) continue;
            auto autosave = handle.workspace.autosave(asset_id);
            if (autosave.is_error()) {
                handle.autosave_healthy = false;
                handle.autosave_error = autosave.status().message();
                return;
            }
        }
        handle.transactions_since_autosave = 0;
        handle.last_autosave_at = now;
        handle.autosave_healthy = true;
        handle.autosave_error.clear();
    }

    ~Impl() {
        std::vector<std::thread> threads;
        {
            std::lock_guard<std::mutex> lock(mutex);
            for (auto& [_, run] : runs) {
                if (run->control) run->control->request_cancel();
                if (run->debug_controller) (void)run->debug_controller->cancel();
                if (run->worker.joinable()) threads.push_back(std::move(run->worker));
            }
        }
        for (auto& thread : threads) {
            if (thread.joinable()) thread.join();
        }
    }

    EngineConfig config;
    concurrency::ThreadPool engine_threads;
    std::shared_ptr<artifact::SharedArtifactBudgetLedger> artifact_budget;
    std::shared_ptr<process::ProcessWorkerBudget> worker_budget;
    mutable std::mutex mutex;
    std::unordered_map<std::string, SessionState> sessions;
    std::unordered_map<std::string, std::shared_ptr<ProjectHandle>> projects;
    std::unordered_map<std::string, std::shared_ptr<RunRecord>> runs;
    std::vector<std::shared_ptr<artifact::SharedArtifactStore>> resolver_artifact_stores;
    std::size_t active_runs = 0;
    mutable resource::ResourceLedger resource_ledger;

    [[nodiscard]] resource::ResourceObservation observe_resources_locked() const {
        resource::ResourceObservation observation;
        observation.active_runs = active_runs;
        const auto thread_stats = engine_threads.stats();
        observation.queued_thread_tasks = thread_stats.global_queue_size +
                                          thread_stats.total_local_queue_size;
        observation.active_thread_tasks = thread_stats.active_cpu_workers +
                                          thread_stats.active_io_workers;

        for (const auto& [_, run] : runs) {
            if (!run->resources) continue;
            const auto process_stats = run->resources->process_pool.stats();
            observation.active_process_workers += process_stats.active_workers;
            observation.idle_process_workers += process_stats.idle_workers;
            observation.active_worker_leases += process_stats.active_leases;
            const auto artifact_stats = run->resources->shared_artifacts.stats();
            observation.shared_allocations += artifact_stats.active_allocations;
            observation.shared_bytes += artifact_stats.total_bytes;
            observation.managed_temp_directories +=
                run->resources->temp_resources.active_resource_count();
        }
        for (const auto& store : resolver_artifact_stores) {
            if (!store) continue;
            const auto stats = store->stats();
            observation.shared_allocations += stats.active_allocations;
            observation.shared_bytes += stats.total_bytes;
        }
        observation.shared_bytes = artifact_budget->bytes();
        const auto total_workers = worker_budget->stats().active_workers;
        observation.active_process_workers = total_workers >= observation.idle_process_workers
            ? total_workers - observation.idle_process_workers : 0;

        return observation;
    }

    void sample_resources_locked(std::string label) const {
        (void)resource_ledger.record(std::move(label), observe_resources_locked());
    }

    [[nodiscard]] SessionSummary make_summary(const SessionState& session) const {
        return session.summary;
    }

    [[nodiscard]] Result<std::vector<BlueprintNodeTemplate>> list_templates() const {
        auto out = builtin_node_templates();
        auto plugins = plugin::list_installed_plugins(config.plugin_store_root);
        if (plugins.is_error()) {
            if (plugins.status().code() == ErrorCode::kFileNotFound) {
                return Result<std::vector<BlueprintNodeTemplate>>::Ok(std::move(out));
            }
            return Result<std::vector<BlueprintNodeTemplate>>::Error(plugins.status());
        }
        for (const auto& entry : plugins.value()) {
            auto package = plugin::inspect_apkg_package(entry.install_root);
            if (package.is_error()) return Result<std::vector<BlueprintNodeTemplate>>::Error(package.status());
            append_plugin_templates(package.value(), out);
        }
        return Result<std::vector<BlueprintNodeTemplate>>::Ok(std::move(out));
    }

    [[nodiscard]] Result<ProductCompileCatalog> build_compile_catalog() const {
        ProductCompileCatalog catalog;
        catalog.options.require_registered_pin_types = true;
        catalog.options.require_external_input_adapters = true;
        catalog.options.enforce_streaming_contracts = true;
        catalog.options.enforce_payload_contracts = true;

        catalog.options.payload_schemas.push_back(
            builtin_payload_schema("BuiltinValue", "value"));
        catalog.options.payload_schemas.push_back(
            builtin_payload_schema("BuiltinSinkSummary", "summary"));
        std::unordered_set<std::string> schema_ids{"BuiltinValue", "BuiltinSinkSummary"};
        std::map<std::string, std::string> type_schemas{
            {"builtin.value", "BuiltinValue"},
            {"builtin.sink_summary", "BuiltinSinkSummary"}};
        const auto remember_type = [&](std::string_view type_id,
                                       std::string_view schema_id,
                                       bool reject_conflict) -> Status {
            if (type_id.empty() || schema_id.empty()) return Status::Ok();
            const auto [found, inserted] = type_schemas.emplace(
                std::string(type_id), std::string(schema_id));
            if (reject_conflict && !inserted && found->second != schema_id) {
                return app_status(
                    ErrorCode::kSchemaViolation,
                    "one pin type id resolves to multiple payload schemas",
                    "compile_catalog.types." + std::string(type_id),
                    "Publish unique type ids or one canonical schema binding.");
            }
            return Status::Ok();
        };

        auto plugins = plugin::list_installed_plugins(config.plugin_store_root);
        if (plugins.is_error() && plugins.status().code() != ErrorCode::kFileNotFound) {
            return Result<ProductCompileCatalog>::Error(plugins.status());
        }
        if (plugins.ok()) {
            for (const auto& entry : plugins.value()) {
                auto package = plugin::inspect_apkg_package(entry.install_root);
                if (package.is_error()) {
                    return Result<ProductCompileCatalog>::Error(package.status());
                }
                for (const auto& file : package.value().files) {
                    if (file.relative_path.generic_string() != "package-spec.json") continue;
                    auto spec = plugin::plugin_package_spec_from_json(file.content);
                    if (spec.is_error()) {
                        return Result<ProductCompileCatalog>::Error(spec.status());
                    }
                    const auto& composite = spec.value().execution.composite;
                    if (composite.has_value()) {
                        for (const auto& binding : composite->public_bindings) {
                            const auto remembered = remember_type(
                                binding.type_id, binding.schema_id, true);
                            if (!remembered.ok()) {
                                return Result<ProductCompileCatalog>::Error(remembered);
                            }
                        }
                    }
                    break;
                }
                for (const auto& file : package.value().files) {
                    const auto path = file.relative_path.generic_string();
                    const bool schema_path = path.rfind("schemas/", 0U) == 0U;
                    const bool interface_path = path.rfind("interfaces/", 0U) == 0U;
                    if (file.kind != plugin::GeneratedFileKind::kSchemaJson &&
                        file.kind != plugin::GeneratedFileKind::kInterfaceJson &&
                        !schema_path && !interface_path) {
                        continue;
                    }
                    auto schema = payload_schema_from_file(file);
                    if (schema.is_error()) {
                        return Result<ProductCompileCatalog>::Error(schema.status());
                    }
                    if (schema_ids.insert(schema.value().schema_id).second) {
                        catalog.options.payload_schemas.push_back(std::move(schema).value());
                    }
                }
            }
        }

        auto templates = list_templates();
        if (templates.is_error()) return Result<ProductCompileCatalog>::Error(templates.status());
        for (const auto& node : templates.value()) {
            for (const auto& socket : node.sockets) {
                const auto remembered = remember_type(
                    socket.type_id, socket.schema_id, false);
                if (!remembered.ok()) {
                    return Result<ProductCompileCatalog>::Error(remembered);
                }
            }
        }
        for (const auto& [type_id, schema_id] : type_schemas) {
            types::PinType type;
            type.id = type_id;
            type.schema_id = schema_id;
            type.contract_version = 1;
            auto registered = catalog.types.register_type(std::move(type));
            if (!registered.ok()) {
                const auto& diagnostic = registered.diagnostics.front();
                return Result<ProductCompileCatalog>::Error(app_status(
                    ErrorCode::kSchemaViolation,
                    diagnostic.message,
                    "compile_catalog.types." + type_id,
                    diagnostic.suggestion));
            }
        }
        return Result<ProductCompileCatalog>::Ok(std::move(catalog));
    }

    [[nodiscard]] std::vector<diagnostics::Diagnostic> validate_socket_graph(
        const blueprint::Graph& graph,
        const std::unordered_map<std::string, runtime::RunContext::DataPayload>& payloads) const {
        std::vector<diagnostics::Diagnostic> diagnostics;
        auto templates = list_templates();
        if (templates.is_error()) {
            diagnostics.push_back(diagnostics::Diagnostic::error(
                "OO-APP-SOCKET-001",
                templates.status().message()));
            diagnostics.back().field_path = "blueprint.node_templates";
            return diagnostics;
        }

        for (const auto& node : graph.nodes) {
            auto payload_it = payloads.find(node.id);
            Json payload_json = Json::object();
            if (payload_it != payloads.end()) {
                payload_json = payload_to_json(payload_it->second);
            }
            for (const auto& templ : templates.value()) {
                if (!template_matches_node(templ, node)) continue;
                for (const auto& socket : templ.sockets) {
                    if (socket.direction != SocketDirection::kInput || !socket.required) continue;
                    if (socket.socket_kind == "exec" &&
                        graph.execution_model !=
                            blueprint::GraphExecutionModel::kHybridToken) {
                        continue;
                    }
                    const bool connected = socket.socket_kind == "exec"
                        ? std::any_of(graph.edges.begin(), graph.edges.end(), [&](const auto& edge) {
                              return edge.kind == blueprint::EdgeKind::kExec &&
                                     edge.to_node_id == node.id &&
                                     edge.to_pin_id == socket.pin_id;
                          })
                        : target_field_already_bound(graph,
                                                     node.id,
                                                     socket.pin_id,
                                                     socket.field_path) ||
                              whole_value_pin_connected(graph,
                                                        node.id,
                                                        socket.pin_id,
                                                        socket.field_path);
                    if (socket.socket_kind == "exec") {
                        if (!connected) {
                            auto diagnostic = diagnostics::Diagnostic::error(
                                "OO-APP-SOCKET-003",
                                "required execution socket is not connected");
                            diagnostic.node_id = node.id;
                            diagnostic.pin_id = socket.pin_id;
                            diagnostic.field_path = "sockets." + socket.socket_id;
                            diagnostic.suggestion =
                                "Connect the action to Flow.Entry or another exec output.";
                            diagnostics.push_back(std::move(diagnostic));
                        }
                        continue;
                    }
                    const bool has_payload = read_json_path_exists(payload_json, socket.field_path);
                    if (!connected && !has_payload && socket.default_value.empty()) {
                        auto diagnostic = diagnostics::Diagnostic::error(
                            "OO-APP-SOCKET-002",
                            "required input socket is not connected and has no payload/default");
                        diagnostic.node_id = node.id;
                        diagnostic.pin_id = socket.pin_id;
                        diagnostic.field_path = "sockets." + socket.socket_id;
                        diagnostic.suggestion = "Connect a value control, adapter, upstream plugin, or provide node payload/default.";
                        diagnostics.push_back(std::move(diagnostic));
                    }
                }
            }
        }
        return diagnostics;
    }

    void append_event_locked(const std::shared_ptr<RunRecord>& run,
                             const runtime::ExecutionEvent& event) {
        if (run->events.size() >= config.event_ring_capacity) {
            run->events.pop_front();
            ++run->dropped_events;
        }
        EngineEvent out;
        out.sequence = run->next_sequence++;
        out.run_id = event.run_id;
        out.node_id = event.node_id;
        out.type = event_type(event.type);
        out.message = event.message;
        out.outcome_id = event.outcome_id;
        out.outcome_class = event.outcome_class;
        out.route_kind = event.route_kind;
        out.target_node_id = event.target_node_id;
        out.target_pin_id = event.target_pin_id;
        out.failure_handled = event.failure_handled;
        run->events.push_back(std::move(out));
        run->status.event_count = run->events.size();
        run->status.dropped_event_count = run->dropped_events;
    }

    [[nodiscard]] compiler::ProgramCompileResult compile_working_project(
        const compiler::BlueprintProgramCompiler& compiler,
        const project::BlueprintAsset& root, const project::ProjectWorkspace& workspace,
        const compiler::CompileOptions& options,
        const std::set<std::string>& external_call_targets) const {
        auto registry = workspace.working_registry();
        if (!registry.ok()) {
            compiler::ProgramCompileResult failed;
            failed.diagnostics.push_back(diagnostics::Diagnostic::from_status(registry.status()));
            return failed;
        }
        return compiler.compile(root, registry.value(),
            [&](const project::AssetId& asset_id) { return workspace.load_working_asset(asset_id); },
            options, external_call_targets);
    }

    [[nodiscard]] Status validate_edit(const blueprint::Graph& graph) const {
        auto catalog = build_compile_catalog();
        if (!catalog.ok()) return catalog.status();
        compiler::GraphCompiler compiler(catalog.value().types);
        for (const auto& diagnostic : compiler.validate_edit(graph, catalog.value().options)) {
            if (diagnostic.severity != diagnostics::Severity::kError &&
                diagnostic.severity != diagnostics::Severity::kFatal) continue;
            return Status::Error(ErrorCode::kSchemaViolation, diagnostic.message, "app.authoring",
                diagnostic.node_id, diagnostic.pin_id, diagnostic.field_path, diagnostic.suggestion);
        }
        return Status::Ok();
    }

    [[nodiscard]] Status apply_patch_locked(SessionState& session,
                                            const GraphPatch& patch) {
        if (running(session.summary.lifecycle) || session.summary.lifecycle == SessionLifecycle::kPaused) {
            return app_status(ErrorCode::kInvalidArgument,
                              "cannot modify graph while the session is running",
                              "session.lifecycle",
                              "Pause, cancel or wait for the active run before editing.");
        }

        auto applied = blueprint::apply_patch(session.document, patch);
        if (applied.is_error()) return applied.status();
        if (!applied.value().changed) return Status::Ok();
        auto valid = validate_edit(applied.value().document.graph);
        if (!valid.ok()) return valid;
        session.document = std::move(applied).value().document;
        session.summary.graph_revision = session.document.revision;
        session.summary.graph_id = session.document.graph.id;
        return Status::Ok();
    }

    [[nodiscard]] Status resolve_composite_nodes(
        blueprint::Graph& graph,
        std::vector<PreparedComposite>& composites) const {
        for (auto& node : graph.nodes) {
            if (node.plugin_id.empty() || node.plugin_id == "openocean.builtin" ||
                node.plugin_id == "openocean.flow" ||
                node.plugin_id == "openocean.language") {
                continue;
            }
            plugin::RuntimeResolveOptions options;
            options.plugin_store_root = config.plugin_store_root;
            options.plugin_id = node.plugin_id;
            options.plugin_version = node.plugin_version;
            auto kind = plugin::resolve_package_execution_kind(options);
            if (kind.is_error()) {
                if (kind.status().code() == ErrorCode::kFieldMissing) continue;
                return kind.status();
            }
            if (kind.value() != plugin::PackageExecutionKind::kBlueprintProgram) {
                continue;
            }
            auto resolved = plugin::resolve_composite_package(options);
            if (resolved.is_error()) return resolved.status();
            const auto declared_node = std::find_if(
                resolved.value().package_spec.nodes.begin(),
                resolved.value().package_spec.nodes.end(),
                [&](const plugin::PackageNodeContract& item) {
                    return item.node_id == node.manifest_node_id;
                });
            if (declared_node == resolved.value().package_spec.nodes.end()) {
                return app_status(
                    ErrorCode::kPluginVersionMismatch,
                    "composite graph node is not declared by the installed package",
                    "graph.nodes[].manifest_node_id",
                    "Reload the node from the installed package template.");
            }
            node.language.kind = blueprint::LanguageNodeKind::kCall;
            node.language.target_asset_id = resolved.value().root_asset.asset_id.value();
            composites.push_back(PreparedComposite{
                node.id, std::move(resolved).value()});
        }
        return Status::Ok();
    }

    [[nodiscard]] Status attach_composite_programs(
        compiler::ExecutionPlan& plan,
        const std::vector<PreparedComposite>& composites,
        const types::TypeRegistry& type_registry,
        const compiler::CompileOptions& compile_options) const {
        if (composites.empty()) return Status::Ok();
        hashing::HashBuilder digest;
        digest.update("openocean.language.composite.v1");
        digest.update(plan.language.digest);
        if (plan.language.root_asset_id.empty()) {
            plan.language.root_asset_id = plan.graph_id;
        }
        for (const auto& prepared : composites) {
            auto composite_program = plugin::compile_composite_program(
                prepared.package, type_registry, compile_options);
            if (composite_program.is_error()) return composite_program.status();
            for (const auto& callable : composite_program.value().callables) {
                const auto duplicate = std::find_if(
                    plan.language.callables.begin(), plan.language.callables.end(),
                    [&](const compiler::CompiledCallable& existing) {
                        return existing.asset_id == callable.asset_id;
                    });
                if (duplicate != plan.language.callables.end()) {
                    if (duplicate->asset_digest != callable.asset_digest ||
                        duplicate->public_bindings != callable.public_bindings) {
                        return app_status(
                            ErrorCode::kPluginVersionMismatch,
                            "composite callable AssetId resolves to conflicting package facts",
                            "language.callables",
                            "Use unique immutable AssetIds or install matching package versions.");
                    }
                } else {
                    plan.language.callables.push_back(callable);
                }
            }
            // Definitions retain their owning asset scope when copied into the root program.
            // A child reused at two call sites is one definition with independent runtime frames.
            for (const auto& callable : composite_program.value().callables) {
                for (const auto& node : callable.nodes) {
                    if (node.language.kind != blueprint::LanguageNodeKind::kCall &&
                        node.language.kind != blueprint::LanguageNodeKind::kInterfaceCall) continue;
                    const compiler::PlanCallSite site{
                        callable.asset_id + "::" + node.node_id, node.language.target_asset_id,
                        node.language.interface_asset_id, node.language.method_id};
                    const auto existing = std::find_if(plan.language.call_sites.begin(), plan.language.call_sites.end(),
                        [&](const auto& value) { return value.node_id == site.node_id; });
                    if (existing != plan.language.call_sites.end() && *existing != site)
                        return app_status(ErrorCode::kPluginVersionMismatch, "scoped callable site has conflicting targets",
                            "language.call_sites", "Rebuild the immutable dependency closure.");
                    if (existing == plan.language.call_sites.end()) plan.language.call_sites.push_back(site);
                }
            }
            for (const auto& site : composite_program.value().composite_call_sites) {
                const auto existing = std::find_if(plan.language.composite_call_sites.begin(), plan.language.composite_call_sites.end(),
                    [&](const auto& value) { return value.node_id == site.node_id; });
                if (existing != plan.language.composite_call_sites.end() && *existing != site)
                    return app_status(ErrorCode::kPluginVersionMismatch, "scoped composite site has conflicting dependency identities",
                        "language.composite_call_sites", "Rebuild the immutable dependency closure.");
                if (existing == plan.language.composite_call_sites.end()) plan.language.composite_call_sites.push_back(site);
            }
            for (const auto& binding : composite_program.value().interface_bindings) {
                const auto duplicate = std::find(
                    plan.language.interface_bindings.begin(),
                    plan.language.interface_bindings.end(), binding);
                if (duplicate == plan.language.interface_bindings.end()) {
                    plan.language.interface_bindings.push_back(binding);
                }
            }

            const auto& spec = *prepared.package.package_spec.execution.composite;
            hashing::HashBuilder lock_digest;
            lock_digest.update("openocean.plugin_dependency_lock.v1");
            std::vector<compiler::CompiledPackageDependency> dependencies;
            for (const auto& dependency : spec.dependencies) {
                lock_digest.update(dependency.plugin_id);
                lock_digest.update(dependency.version);
                lock_digest.update(dependency.package_digest);
                lock_digest.update(dependency.interface_hash);
                dependencies.push_back({dependency.plugin_id, dependency.version,
                                        dependency.package_digest,
                                        dependency.interface_hash});
            }
            std::sort(dependencies.begin(), dependencies.end(),
                      [](const auto& lhs, const auto& rhs) {
                          return std::tie(lhs.plugin_id, lhs.plugin_version,
                                          lhs.package_digest, lhs.interface_hash) <
                                 std::tie(rhs.plugin_id, rhs.plugin_version,
                                          rhs.package_digest, rhs.interface_hash);
                      });
            const auto lock_hex = lock_digest.finalize().to_hex();
            plan.language.call_sites.push_back({
                prepared.node_id, spec.root_asset_id, {}, {}});
            plan.language.composite_call_sites.push_back({
                prepared.node_id,
                prepared.package.entry.plugin_id,
                prepared.package.entry.plugin_version,
                prepared.package.entry.package_digest,
                spec.root_asset_id,
                lock_hex,
                std::move(dependencies),
                spec.max_call_depth});
            digest.update(prepared.node_id);
            digest.update(prepared.package.entry.plugin_id);
            digest.update(prepared.package.entry.plugin_version);
            digest.update(prepared.package.entry.package_digest);
            digest.update(spec.root_asset_id);
            digest.update(spec.content_digest);
            digest.update(spec.execution_digest);
            digest.update(lock_hex);
        }
        std::sort(plan.language.callables.begin(), plan.language.callables.end(),
                  [](const auto& lhs, const auto& rhs) {
                      return lhs.asset_id < rhs.asset_id;
                  });
        std::sort(plan.language.call_sites.begin(), plan.language.call_sites.end(),
                  [](const auto& lhs, const auto& rhs) {
                      return lhs.node_id < rhs.node_id;
                  });
        std::sort(plan.language.composite_call_sites.begin(),
                  plan.language.composite_call_sites.end(),
                  [](const auto& lhs, const auto& rhs) {
                      return lhs.node_id < rhs.node_id;
                  });
        plan.language.digest = digest.finalize().to_hex();
        return Status::Ok();
    }

    [[nodiscard]] Status prepare_runtime(const std::string& run_id,
                                         blueprint::Graph& graph,
                                         const std::unordered_map<std::string, runtime::RunContext::DataPayload>& payloads,
                                         artifact::SharedArtifactStore& artifact_store,
                                         process::ProcessPoolManager& pool,
                                         runtime::NodeExecutorRegistry& executors,
                                         simulation::StatefulExecutorFactoryRegistry&
                                             stateful_executors,
                                         const concurrency::CancellationToken& run_cancellation) const {
        nodes::BuiltinRuntimeOptions builtin_options;
        builtin_options.allow_output_overwrite = false;
        builtin_options.max_payload_bytes = std::size_t{64U} * 1024U * 1024U;
        const auto artifact_root = config.workspace_root / "artifacts" / run_id;
        auto artifact_dir = ensure_directory(artifact_root, "workspace.artifacts");
        if (!artifact_dir.ok()) return artifact_dir;

        for (const auto& node : graph.nodes) {
            if (node.manifest_node_id.rfind("Builtin.Value.", 0) == 0 ||
                node.manifest_node_id == "Builtin.Constant") {
                if (auto it = payloads.find(node.id); it != payloads.end()) {
                    builtin_options.constant_payloads.emplace(node.id, it->second);
                }
            }
            if (node.manifest_node_id.rfind("Builtin.Sink.", 0) == 0) {
                std::filesystem::path sink_path;
                if (auto it = payloads.find(node.id); it != payloads.end()) {
                    auto payload = payload_to_json(it->second);
                    if (payload.is_object() && payload.contains("path") && payload["path"].is_string()) {
                        sink_path = payload["path"].get<std::string>();
                    }
                }
                if (sink_path.empty()) {
                    const auto extension = node.manifest_node_id == "Builtin.Sink.PlotPreview"
                        ? ".preview.json"
                        : ".json";
                    sink_path = artifact_root / (node.id + extension);
                } else {
                    if (unsafe_relative_path(sink_path)) {
                        return app_status(ErrorCode::kInvalidArgument,
                                          "builtin sink path must be a safe relative artifact path",
                                          "node_payload.path",
                                          "Use a relative file name under the run artifact directory.");
                    }
                    sink_path = artifact_root / sink_path;
                }
                builtin_options.save_paths.emplace(node.id, std::move(sink_path));
            }
        }
        auto builtin_install = nodes::install_builtin_node_executors(executors, builtin_options);
        if (!builtin_install.ok()) return builtin_install;

        process::ProtocolWorkerRuntimeOptions runtime_options;
        runtime_options.pool_manager = &pool;
        runtime_options.require_cache_identity = true;
        command::CommandRuntimeOptions command_options;
        command_options.require_cache_identity = true;
        command_options.worker_budget = worker_budget;
        command_options.budget_owner = pool.budget_owner();
        bool has_command_runtime = false;

        std::set<std::pair<std::string, std::string>> resolved_plugins;
        std::set<std::string> stateful_manifests;
        for (const auto& node : graph.nodes) {
            if (node.plugin_id.empty()) continue;
            if (node.plugin_id == "openocean.builtin" ||
                node.plugin_id == "openocean.flow" ||
                node.plugin_id == "openocean.language") {
                continue;
            }

            plugin::RuntimeResolveOptions options;
            options.plugin_store_root = config.plugin_store_root;
            options.plugin_id = node.plugin_id;
            options.plugin_version = node.plugin_version;
            options.process_root = config.process_pool_root / run_id;
            options.shared_artifacts = &artifact_store;
            if (!config.export_root.empty()) {
                options.environment["OPENOCEAN_EXPORT_ROOT"] = config.export_root.string();
            }

            auto execution_kind = plugin::resolve_package_execution_kind(options);
            const bool generic_cli = execution_kind.ok() &&
                execution_kind.value() == plugin::PackageExecutionKind::kGenericCli;
            if (execution_kind.is_error() &&
                execution_kind.status().code() != ErrorCode::kFieldMissing) {
                return execution_kind.status();
            }
            if (execution_kind.ok() && execution_kind.value() ==
                    plugin::PackageExecutionKind::kBlueprintProgram) {
                continue;
            }
            if (generic_cli) {
                auto resolved = plugin::resolve_command_runtime(options, node.manifest_node_id);
                if (resolved.is_error()) return resolved.status();
                if (node.execution.mode != simulation::NodeExecutionMode::kBatch) {
                    return app_status(
                        ErrorCode::kPluginVersionMismatch,
                        "generic CLI plugins only support batch execution",
                        "node.execution.mode",
                        "Use a native process worker for scheduled or stateful execution.");
                }
                auto patch = plugin::patch_graph_node_for_command_runtime(
                    graph, resolved.value().package.manifest, resolved.value(), node.id);
                if (!patch.ok()) return patch;
                command_options.default_manifest_node_id = resolved.value().manifest_node_id;
                command_options.specs_by_manifest_node_id.emplace(
                    resolved.value().manifest_node_id, resolved.value().spec);
                command_options.specs_by_node_id.emplace(node.id, resolved.value().spec);
                has_command_runtime = true;
                resolved_plugins.emplace(node.plugin_id, node.plugin_version);
                continue;
            }

            auto resolved = plugin::resolve_process_worker_runtime(options, node.manifest_node_id);
            if (resolved.is_error()) return resolved.status();
            if (node.execution.mode != simulation::NodeExecutionMode::kBatch &&
                resolved.value().spec.worker.protocol_version !=
                    process::kProcessWorkerProtocolV4) {
                return app_status(
                    ErrorCode::kPluginVersionMismatch,
                    "scheduled process plugin requires openocean.process_worker.v4",
                    "node.execution.mode",
                    "Use v1-v3 plugins only as batch nodes or publish a v4 stateful worker.");
            }

            auto patch = plugin::patch_graph_node_for_runtime(graph,
                                                              resolved.value().package.manifest,
                                                              resolved.value().spec,
                                                              node.id);
            if (!patch.ok()) return patch;

            runtime_options.default_manifest_node_id =
                resolved.value().spec.pool_key.manifest_node_id;
            runtime_options.specs_by_manifest_node_id.emplace(
                resolved.value().spec.pool_key.manifest_node_id,
                resolved.value().spec);
            runtime_options.specs_by_node_id.emplace(node.id, resolved.value().spec);
            if (resolved.value().spec.worker.protocol_version ==
                    process::kProcessWorkerProtocolV4 &&
                stateful_manifests.insert(
                    resolved.value().spec.pool_key.manifest_node_id).second) {
                auto stateful_status = process::install_protocol_worker_stateful_executor(
                    stateful_executors, resolved.value().spec, pool, run_id, run_cancellation);
                if (!stateful_status.ok()) return stateful_status;
            }
            resolved_plugins.emplace(node.plugin_id, node.plugin_version);
        }

        for (const auto& [node_id, payload] : payloads) {
            runtime_options.default_inputs_by_node_id.emplace(node_id, payload);
            command_options.default_inputs_by_node_id.emplace(node_id, payload);
        }

        auto install = process::install_protocol_worker_node_executor(
            executors,
            std::move(runtime_options));
        if (!install.ok()) return install;
        if (has_command_runtime) {
            auto command_install = command::install_command_node_executor(
                executors, std::move(command_options));
            if (!command_install.ok()) return command_install;
        }

        (void)resolved_plugins;
        return Status::Ok();
    }

    [[nodiscard]] Status prepare_composite_runtime(
        const std::string& run_id,
        compiler::ExecutionPlan& plan,
        artifact::SharedArtifactStore& artifact_store,
        process::ProcessPoolManager& pool,
        runtime::NodeExecutorRegistry& executors,
        simulation::StatefulExecutorFactoryRegistry& stateful_executors,
        const concurrency::CancellationToken& run_cancellation) const {
        process::ProtocolWorkerRuntimeOptions process_options;
        process_options.pool_manager = &pool;
        process_options.require_cache_identity = true;
        command::CommandRuntimeOptions command_options;
        command_options.require_cache_identity = true;
        command_options.worker_budget = worker_budget;
        command_options.budget_owner = pool.budget_owner();
        std::set<std::string> stateful_executor_keys;

        for (auto& callable : plan.language.callables) {
            for (auto& node : callable.nodes) {
                if (node.plugin_id.empty() ||
                    node.plugin_id == "openocean.builtin" ||
                    node.plugin_id == "openocean.flow" ||
                    node.plugin_id == "openocean.language" ||
                    node.language.kind == blueprint::LanguageNodeKind::kCall ||
                    node.language.kind == blueprint::LanguageNodeKind::kInterfaceCall) {
                    continue;
                }

                plugin::RuntimeResolveOptions options;
                options.plugin_store_root = config.plugin_store_root;
                options.plugin_id = node.plugin_id;
                options.plugin_version = node.plugin_version;
                options.process_root = config.process_pool_root / run_id;
                options.shared_artifacts = &artifact_store;
                if (!config.export_root.empty()) {
                    options.environment["OPENOCEAN_EXPORT_ROOT"] =
                        config.export_root.string();
                }

                auto execution_kind = plugin::resolve_package_execution_kind(options);
                if (execution_kind.is_error()) return execution_kind.status();
                if (execution_kind.value() ==
                    plugin::PackageExecutionKind::kBlueprintProgram) {
                    return app_status(
                        ErrorCode::kCacheCorrupt,
                        "nested composite node was not compiled into a CallFrame",
                        "language.callables[].nodes",
                        "Rebuild the composite package against its exact dependency lock.");
                }

                if (execution_kind.value() ==
                    plugin::PackageExecutionKind::kGenericCli) {
                    auto resolved = plugin::resolve_command_runtime(
                        options, node.manifest_node_id);
                    if (resolved.is_error()) return resolved.status();
                    auto patched = plugin::patch_plan_node_for_command_runtime(
                        node, resolved.value().package.manifest, resolved.value());
                    if (!patched.ok()) return patched;
                    const auto key = runtime::node_executor_key(node);
                    command_options.default_manifest_node_id = node.manifest_node_id;
                    command_options.specs_by_executor_key.emplace(
                        key, resolved.value().spec);
                    continue;
                }

                auto resolved = plugin::resolve_process_worker_runtime(
                    options, node.manifest_node_id);
                if (resolved.is_error()) return resolved.status();
                auto patched = plugin::patch_plan_node_for_runtime(
                    node, resolved.value().package.manifest, resolved.value().spec);
                if (!patched.ok()) return patched;
                const auto key = runtime::node_executor_key(node);
                process_options.default_manifest_node_id = node.manifest_node_id;
                process_options.specs_by_executor_key.emplace(
                    key, resolved.value().spec);
                if (node.execution.mode != simulation::NodeExecutionMode::kBatch) {
                    if (resolved.value().spec.worker.protocol_version !=
                        process::kProcessWorkerProtocolV4) {
                        return app_status(
                            ErrorCode::kPluginVersionMismatch,
                            "scheduled composite process node requires worker v4",
                            "language.callables[].nodes[].execution.mode",
                            "Publish a v4 stateful worker or use batch execution.");
                    }
                    if (stateful_executor_keys.insert(key).second) {
                        auto status = process::install_protocol_worker_stateful_executor(
                            stateful_executors, resolved.value().spec, pool, run_id, run_cancellation);
                        if (!status.ok()) return status;
                    }
                }
            }
        }

        if (!process_options.specs_by_executor_key.empty()) {
            auto status = process::install_protocol_worker_node_executor(
                executors, std::move(process_options));
            if (!status.ok()) return status;
        }
        if (!command_options.specs_by_executor_key.empty()) {
            auto status = command::install_command_node_executor(
                executors, std::move(command_options));
            if (!status.ok()) return status;
        }
        return Status::Ok();
    }

    [[nodiscard]] EngineRunStatus execute_run(const std::string& session_id,
                                              const std::shared_ptr<RunRecord>& run,
                                              blueprint::BlueprintDocument document,
                                              const RunOptions& options) {
        const auto run_id = options.run_id;
        auto graph = document.graph;
        auto payloads = runtime_payloads(document);
        {
            std::lock_guard<std::mutex> lock(mutex);
            run->status.lifecycle = SessionLifecycle::kRunning;
        }
        std::optional<ProjectBinding> project_binding;
        std::shared_ptr<ProjectHandle> project_handle;
        {
            std::lock_guard<std::mutex> lock(mutex);
            const auto session = sessions.find(session_id);
            if (session != sessions.end()) project_binding = session->second.project_binding;
            if (project_binding.has_value()) {
                const auto project = projects.find(project_binding->project_id);
                if (project != projects.end()) project_handle = project->second;
            }
        }

        api::RunnerResult result;
        result.stage = api::RunnerStage::kRequestValidation;
        result.status = api::RunnerStatus::kRuntimeFailed;

        std::vector<PreparedComposite> composites;
        auto dir_status = resolve_composite_nodes(graph, composites);
        const bool composite_resolved = dir_status.ok();
        if (!dir_status.ok()) {
            result.diagnostics.push_back(diagnostics::Diagnostic::error(
                "OO-APP-ENGINE-COMPOSITE-001", dir_status.message()));
            result.status = api::RunnerStatus::kInvalidRequest;
        }
        if (dir_status.ok()) dir_status = ensure_directory(config.cache_root, "cache_root");
        if (dir_status.ok()) dir_status = ensure_directory(config.snapshot_root, "snapshot_root");
        if (dir_status.ok()) dir_status = ensure_directory(config.report_root, "report_root");
        if (dir_status.ok() && options.write_trace) {
            dir_status = ensure_directory(config.trace_root, "trace_root");
        }
        if (dir_status.ok()) dir_status = ensure_directory(config.process_pool_root, "process_pool_root");
        if (!dir_status.ok()) {
            if (composite_resolved) {
                result.diagnostics.push_back(diagnostics::Diagnostic::error(
                    "OO-APP-ENGINE-DIR-001",
                    dir_status.message()));
                result.status = api::RunnerStatus::kInvalidRequest;
            }
        } else {
            auto& artifact_store = run->resources->shared_artifacts;
            auto& pool = run->resources->process_pool;
            runtime::NodeExecutorRegistry executors;
            simulation::StatefulExecutorFactoryRegistry stateful_executors;

            auto socket_diagnostics = validate_socket_graph(graph, payloads);
            if (!socket_diagnostics.empty()) {
                result.diagnostics = std::move(socket_diagnostics);
                result.status = api::RunnerStatus::kInvalidRequest;
                result.stage = api::RunnerStage::kRequestValidation;
            } else {
                auto runtime_status = prepare_runtime(run_id,
                                                      graph,
                                                      payloads,
                                                      artifact_store,
                                                      pool,
                                                      executors,
                                                      stateful_executors, run->control->cancellation_token());
                if (!runtime_status.ok()) {
                    result.diagnostics.push_back(diagnostics::Diagnostic::error(
                        "OO-APP-ENGINE-RUNTIME-001",
                        runtime_status.message()));
                    result.status = api::RunnerStatus::kInvalidRequest;
                    result.stage = api::RunnerStage::kRequestValidation;
                } else {
                    document.graph = graph;
                    auto document_status = document.refresh_content_digest();
                    if (!document_status.ok()) {
                        result.diagnostics.push_back(diagnostics::Diagnostic::error(
                            "OO-APP-ENGINE-DOCUMENT-001",
                            document_status.message()));
                        result.status = api::RunnerStatus::kInvalidRequest;
                        result.stage = api::RunnerStage::kRequestValidation;
                    } else {
                        auto catalog = build_compile_catalog();
                        if (catalog.is_error()) {
                            result.diagnostics.push_back(diagnostics::Diagnostic::error(
                                "OO-APP-ENGINE-CATALOG-001",
                                catalog.status().message()));
                            result.status = api::RunnerStatus::kInvalidRequest;
                            result.stage = api::RunnerStage::kRequestValidation;
                        } else {
                            auto catalog_value = std::move(catalog).value();
                            api::RunnerRequest request;
                            request.blueprint_document = std::move(document);
                            request.compile_options = catalog_value.options;
                            request.compile_options.plan_id_prefix = "app";
                            request.run_id = run_id;
                            request.workflow_name = options.workflow_name.empty()
                                ? "OpenOcean Facade run"
                                : options.workflow_name;
                            request.cache_root = options.cache_root.empty()
                                ? config.cache_root / run_id
                                : options.cache_root;
                            request.snapshot_path = options.snapshot_path;
                            request.resume_snapshot_path = options.resume_snapshot_path;
                            if (options.write_trace) {
                                request.trace_config = trace::TraceSessionConfig{};
                                request.trace_config->output_path = options.trace_path;
                            }
                            request.node_executors = &executors;
                            request.stateful_executors = &stateful_executors;
                            request.run_control = run->control;
                            request.debug_controller = run->debug_controller;
                            request.thread_pool = &run->resources->thread_pool;
                            request.resource_manager = &run->resources->temp_resources;
                            request.event_sink = [this, run](const runtime::ExecutionEvent& event) {
                                std::lock_guard<std::mutex> lock(mutex);
                                append_event_locked(run, event);
                                sample_resources_locked("runtime.event");
                            };
                            request.simulation_options = options.simulation_options;
                            if (request.blueprint_document->simulation.enabled) {
                                if (!request.simulation_options.has_value()) {
                                    request.simulation_options = simulation::SimulationRunOptions{};
                                }
                                request.simulation_options->external_event_control =
                                    run->simulation_control;
                                request.simulation_options->status_sink =
                                    [this, run](const simulation::SimulationStatus& status) {
                                        std::lock_guard<std::mutex> lock(mutex);
                                        run->status.simulation = status;
                                    };
                            }

                            bool language_compile_ok = true;
                            if (!project_binding.has_value() && !composites.empty()) {
                                compiler::GraphCompiler graph_compiler(catalog_value.types);
                                auto compiled = graph_compiler.compile(
                                    *request.blueprint_document,
                                    request.compile_options);
                                result.diagnostics.insert(
                                    result.diagnostics.end(),
                                    compiled.diagnostics.begin(),
                                    compiled.diagnostics.end());
                                if (!compiled.ok() || !compiled.plan.has_value()) {
                                    result.status = api::RunnerStatus::kCompileFailed;
                                    language_compile_ok = false;
                                } else {
                                    request.precompiled_plan = std::move(*compiled.plan);
                                }
                            }
                            if (project_binding.has_value()) {
                                if (!project_handle) {
                                    result.diagnostics.push_back(diagnostics::Diagnostic::error(
                                        "OO-APP-LANGUAGE-PROJECT-001",
                                        "Bound Blueprint project is no longer open"));
                                    result.status = api::RunnerStatus::kInvalidRequest;
                                    language_compile_ok = false;
                                } else {
                                    std::lock_guard<std::mutex> project_lock(project_handle->mutex);
                                    auto root_asset = project_handle->workspace.load_working_asset(
                                        project_binding->asset_id);
                                    if (!root_asset.ok()) {
                                        result.diagnostics.push_back(
                                            diagnostics::Diagnostic::from_status(root_asset.status()));
                                        result.status = api::RunnerStatus::kCompileFailed;
                                        language_compile_ok = false;
                                    } else {
                                        compiler::BlueprintProgramCompiler program_compiler(
                                            catalog_value.types);
                                        auto compile_root = std::move(root_asset).value();
                                        compile_root.document = *request.blueprint_document;
                                        std::set<std::string> external_call_targets;
                                        for (const auto& prepared : composites) {
                                            external_call_targets.insert(
                                                prepared.package.root_asset.asset_id.value());
                                        }
                                        auto program = compile_working_project(program_compiler,
                                            compile_root, project_handle->workspace,
                                            request.compile_options, external_call_targets);
                                        if (!program.ok() || !program.plan.has_value()) {
                                            result.diagnostics.insert(
                                                result.diagnostics.end(),
                                                program.diagnostics.begin(),
                                                program.diagnostics.end());
                                            result.status = api::RunnerStatus::kCompileFailed;
                                            language_compile_ok = false;
                                        } else {
                                            request.precompiled_plan = std::move(*program.plan);
                                        }
                                    }
                                }
                            }
                            if (language_compile_ok && !composites.empty()) {
                                if (!request.precompiled_plan.has_value()) {
                                    result.diagnostics.push_back(
                                        diagnostics::Diagnostic::error(
                                            "OO-APP-COMPOSITE-PLAN-001",
                                            "Composite package requires a precompiled execution plan"));
                                    result.status = api::RunnerStatus::kCompileFailed;
                                    language_compile_ok = false;
                                } else {
                                    auto attached = attach_composite_programs(
                                        *request.precompiled_plan, composites,
                                        catalog_value.types, request.compile_options);
                                    if (!attached.ok()) {
                                        result.diagnostics.push_back(
                                            diagnostics::Diagnostic::from_status(attached));
                                        result.status = api::RunnerStatus::kCompileFailed;
                                        language_compile_ok = false;
                                    }
                                }
                            }
                            if (language_compile_ok &&
                                request.precompiled_plan.has_value()) {
                                auto composite_runtime = prepare_composite_runtime(
                                    run_id, *request.precompiled_plan,
                                    artifact_store, pool, executors,
                                    stateful_executors, run->control->cancellation_token());
                                if (!composite_runtime.ok()) {
                                    result.diagnostics.push_back(
                                        diagnostics::Diagnostic::from_status(
                                            composite_runtime));
                                    result.status = api::RunnerStatus::kInvalidRequest;
                                    language_compile_ok = false;
                                }
                            }
                            if (language_compile_ok) {
                                api::Runner runner(std::move(catalog_value.types));
                                result = runner.run(request);
                            }
                        }
                    }
                }
            }
        }

        const auto lifecycle = lifecycle_from_result(result);
        if (run->debug_controller) {
            run->debug_controller->complete(result.ok(),
                                            result.ok() ? std::string{} : "debug run failed");
        }
        std::optional<resource::FailureArtifactReport> failure_artifacts;
        if (lifecycle == SessionLifecycle::kFailed) {
            auto materialized = resource::finalize_failure_resources(
                run->resources->temp_resources,
                config.snapshot_root / (run_id + ".failure_artifacts"));
            if (materialized.ok()) {
                failure_artifacts = std::move(materialized).value();
            } else {
                result.diagnostics.push_back(diagnostics::Diagnostic::error(
                    "OO-APP-ENGINE-FAILURE-ARTIFACT-001",
                    materialized.status().message()));
            }
        } else {
            run->resources->temp_resources.force_release_all();
        }

        {
            std::lock_guard<std::mutex> lock(mutex);
            sample_resources_locked("run.draining");
        }
        run->resources->process_pool.shutdown();
        run->resources->shared_artifacts.shutdown();

        EngineRunStatus final_status;
        final_status.session_id = session_id;
        final_status.run_id = run_id;
        final_status.lifecycle = lifecycle;
        final_status.stage = result.stage;
        final_status.status = result.status;
        final_status.execution = result.execution;
        final_status.snapshot_path = options.snapshot_path;
        final_status.report_path = options.report_path;
        final_status.trace_path = options.trace_path;
        final_status.trace_summary = result.trace_summary;
        final_status.diagnostics = result.diagnostics;
        final_status.simulation = result.simulation_status;

        {
            std::lock_guard<std::mutex> lock(mutex);
            if (active_runs > 0U) --active_runs;
            sample_resources_locked("run.finished");
            final_status.resources = resource_ledger.summary();
            final_status.event_count = run->events.size();
            final_status.dropped_event_count = run->dropped_events;
        }

        Status resource_status = Status::Ok();
        std::error_code snapshot_ec;
        if (std::filesystem::is_regular_file(options.snapshot_path, snapshot_ec) &&
            !snapshot_ec) {
            resource_status = append_resource_facts(options.snapshot_path,
                                                    final_status.resources);
            if (resource_status.ok() && run->debug_controller) {
                resource_status = append_debug_facts(options.snapshot_path,
                                                     *run->debug_controller);
            }
            if (resource_status.ok() && failure_artifacts.has_value()) {
                resource_status = append_failure_artifact_facts(
                    options.snapshot_path, *failure_artifacts);
            }
        }
        if (!resource_status.ok()) {
            final_status.lifecycle = SessionLifecycle::kFailed;
            final_status.status = api::RunnerStatus::kSnapshotFailed;
            final_status.diagnostics.push_back(diagnostics::Diagnostic::error(
                "OO-APP-ENGINE-RESOURCE-SNAPSHOT-001",
                resource_status.message()));
        }

        if (options.write_report && result.ok()) {
            auto report_status = write_report_from_snapshot(options.snapshot_path,
                                                            options.report_path);
            if (!report_status.ok()) {
                final_status.lifecycle = SessionLifecycle::kFailed;
                final_status.status = api::RunnerStatus::kSnapshotFailed;
                final_status.diagnostics.push_back(diagnostics::Diagnostic::error(
                    "OO-APP-ENGINE-REPORT-001",
                    report_status.message()));
            }
        }

        {
            std::lock_guard<std::mutex> lock(mutex);
            run->status = final_status;

            if (auto session_it = sessions.find(session_id); session_it != sessions.end()) {
                session_it->second.summary.lifecycle = final_status.lifecycle;
                session_it->second.summary.active_run_id.clear();
                session_it->second.summary.last_snapshot_path = final_status.snapshot_path;
            }
        }
        return final_status;
    }

    [[nodiscard]] Result<std::shared_ptr<RunRecord>> begin_run_locked(
        const std::string& session_id,
        RunOptions& options,
        blueprint::BlueprintDocument& document) {
        auto session_it = sessions.find(session_id);
        if (session_it == sessions.end()) {
            return Result<std::shared_ptr<RunRecord>>::Error(app_status(
                ErrorCode::kInvalidArgument,
                "session does not exist: " + session_id,
                "session_id",
                "Create a session before starting a run."));
        }
        if (running(session_it->second.summary.lifecycle)) {
            return Result<std::shared_ptr<RunRecord>>::Error(app_status(
                ErrorCode::kInvalidArgument,
                "session already has an active run",
                "session.lifecycle",
                "Wait, pause/cancel, or use a different session."));
        }
        if (active_runs >= config.max_concurrent_runs) {
            return Result<std::shared_ptr<RunRecord>>::Error(app_status(
                ErrorCode::kResourceExhausted,
                "engine concurrent run limit reached",
                "max_concurrent_runs",
                "Wait for an active run to finish or raise the engine limit."));
        }

        if (options.run_id.empty()) options.run_id = make_run_id(session_id);
        if (!valid_id(options.run_id)) {
            return Result<std::shared_ptr<RunRecord>>::Error(app_status(
                ErrorCode::kInvalidArgument,
                "run id is invalid",
                "run_id",
                "Use letters, digits, dot, dash or underscore."));
        }
        if (options.snapshot_path.empty()) {
            options.snapshot_path = config.snapshot_root / (options.run_id + ".json");
        }
        if (options.write_report && options.report_path.empty()) {
            options.report_path = config.report_root / (options.run_id + ".html");
        }
        if (options.write_trace && options.trace_path.empty()) {
            options.trace_path = config.trace_root / (options.run_id + ".ootrace");
        }

        auto run = std::make_shared<RunRecord>();
        try {
            run->resources = std::make_shared<RunResourceBundle>(config, engine_threads, artifact_budget, worker_budget);
        } catch (const std::exception&) {
            return Result<std::shared_ptr<RunRecord>>::Error(app_status(
                ErrorCode::kResourceExhausted,
                "unable to allocate run infrastructure",
                "run.resources",
                "Reduce concurrent runs or available worker counts."));
        }
        run->control = std::make_shared<runtime::RunControl>();
        run->simulation_control =
            std::make_shared<simulation::SimulationEventControl>();
        if (options.debug_config.has_value()) {
            options.debug_config->run_id = options.run_id;
            auto controller = debug::DebugController::create(*options.debug_config);
            if (!controller.ok()) return Result<std::shared_ptr<RunRecord>>::Error(
                controller.status());
            auto started = controller.value()->start();
            if (!started.ok()) return Result<std::shared_ptr<RunRecord>>::Error(started);
            run->debug_controller = std::move(controller).value();
        }
        run->status.session_id = session_id;
        run->status.run_id = options.run_id;
        run->status.lifecycle = SessionLifecycle::kRunning;
        run->status.snapshot_path = options.snapshot_path;
        run->status.report_path = options.report_path;
        run->status.trace_path = options.trace_path;

        document = session_it->second.document;
        session_it->second.summary.lifecycle = SessionLifecycle::kRunning;
        session_it->second.summary.active_run_id = options.run_id;
        runs[options.run_id] = run;
        ++active_runs;
        sample_resources_locked("run.started");
        return Result<std::shared_ptr<RunRecord>>::Ok(std::move(run));
    }
};

OpenOceanEngine::OpenOceanEngine(EngineConfig config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}

OpenOceanEngine::~OpenOceanEngine() = default;

Result<SessionSummary> OpenOceanEngine::create_session(std::string session_id,
                                                       blueprint::Graph initial_graph) {
    if (!valid_id(session_id)) {
        return Result<SessionSummary>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "session id is invalid",
            "session_id",
            "Use letters, digits, dot, dash or underscore."));
    }

    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->sessions.find(session_id) != impl_->sessions.end()) {
        return Result<SessionSummary>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "session already exists: " + session_id,
            "session_id",
            "Use a unique session id."));
    }

    Impl::SessionState session;
    if (initial_graph.id.empty()) {
        initial_graph.id = session_id + ".graph";
        if (initial_graph.metadata.name.empty()) initial_graph.metadata.name = session_id;
        auto document = blueprint::BlueprintDocument::from_graph(std::move(initial_graph));
        if (document.is_error()) return Result<SessionSummary>::Error(document.status());
        session.document = std::move(document).value();
    } else {
        auto document = blueprint::BlueprintDocument::from_graph(std::move(initial_graph));
        if (document.is_error()) {
            return Result<SessionSummary>::Error(document.status());
        }
        session.document = std::move(document).value();
    }
    auto valid = impl_->validate_edit(session.document.graph);
    if (!valid.ok()) return Result<SessionSummary>::Error(valid);
    session.summary.session_id = session_id;
    session.summary.graph_id = session.document.graph.id;
    session.summary.graph_revision = session.document.revision;
    session.summary.lifecycle = SessionLifecycle::kIdle;
    auto summary = session.summary;
    impl_->sessions.emplace(std::move(session_id), std::move(session));
    return Result<SessionSummary>::Ok(std::move(summary));
}

Status OpenOceanEngine::close_session(const std::string& session_id) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->sessions.find(session_id);
    if (it == impl_->sessions.end()) {
        return app_status(ErrorCode::kInvalidArgument,
                          "session does not exist: " + session_id,
                          "session_id",
                          "Close only existing sessions.");
    }
    if (running(it->second.summary.lifecycle) ||
        it->second.summary.lifecycle == SessionLifecycle::kPaused) {
        return app_status(ErrorCode::kInvalidArgument,
                          "cannot close a running session",
                          "session.lifecycle",
                          "Cancel the active run before closing the session.");
    }
    impl_->sessions.erase(it);
    return Status::Ok();
}

std::vector<SessionSummary> OpenOceanEngine::list_sessions() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::vector<SessionSummary> out;
    out.reserve(impl_->sessions.size());
    for (const auto& [_, session] : impl_->sessions) {
        out.push_back(impl_->make_summary(session));
    }
    return out;
}

[[nodiscard]] bool socket_contracts_compatible(
    const BlueprintSocketDescriptor& source,
    const BlueprintSocketDescriptor& target) {
    if (source.socket_kind != "data" || target.socket_kind != "data") return false;
    const bool type_compatible = source.schema_id == target.schema_id ||
                                 source.value_type == target.value_type;
    if (!type_compatible) return false;
    if (!source.shape.empty() && !target.shape.empty() && source.shape != target.shape) {
        return false;
    }
    if (!source.unit.empty() && !target.unit.empty() && source.unit != target.unit) {
        return false;
    }
    for (const auto& required_tag : target.semantic_tags) {
        if (std::find(source.semantic_tags.begin(), source.semantic_tags.end(), required_tag) ==
            source.semantic_tags.end()) {
            return false;
        }
    }
    return true;
}

Result<ProjectSummary> OpenOceanEngine::create_project(const fs::path& root,
                                                       std::string name) {
    auto store = project::ProjectStore::create(project::ProjectCreateOptions{
        .root = root, .name = std::move(name), .asset_id_generator = {}});
    if (store.is_error()) return Result<ProjectSummary>::Error(store.status());
    auto workspace = project::ProjectWorkspace::open(std::move(store).value());
    if (workspace.is_error()) return Result<ProjectSummary>::Error(workspace.status());
    auto handle = std::make_shared<Impl::ProjectHandle>(std::move(workspace).value());
    handle->workspace.set_asset_validator([engine = impl_.get()](const project::BlueprintAsset& asset) {
        return engine->validate_edit(asset.document.graph);
    });
    const auto project_id = handle->workspace.store().manifest().project_id.value();
    ProjectSummary summary{
        .project_id = project_id,
        .name = handle->workspace.store().manifest().name,
        .root = handle->workspace.store().root(),
        .mode = handle->workspace.store().mode(),
        .journal_sequence = handle->workspace.sequence(),
        .active_asset_count = handle->workspace.list_working_assets().size(),
        .transactions_since_autosave = 0,
        .autosave_healthy = true,
        .autosave_error = {},
    };
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->projects.contains(project_id)) return Result<ProjectSummary>::Error(app_status(
        ErrorCode::kInvalidArgument, "project is already open: " + project_id,
        "project_id", "Reuse or close the existing project handle."));
    impl_->projects.emplace(project_id, std::move(handle));
    return Result<ProjectSummary>::Ok(std::move(summary));
}

Result<ProjectSummary> OpenOceanEngine::open_project(
    const fs::path& root, project::ProjectOpenMode mode) {
    auto store = project::ProjectStore::open(root, mode);
    if (store.is_error()) return Result<ProjectSummary>::Error(store.status());
    auto workspace = project::ProjectWorkspace::open(std::move(store).value());
    if (workspace.is_error()) return Result<ProjectSummary>::Error(workspace.status());
    auto handle = std::make_shared<Impl::ProjectHandle>(std::move(workspace).value());
    handle->workspace.set_asset_validator([engine = impl_.get()](const project::BlueprintAsset& asset) {
        return engine->validate_edit(asset.document.graph);
    });
    const auto project_id = handle->workspace.store().manifest().project_id.value();
    ProjectSummary summary{
        .project_id = project_id,
        .name = handle->workspace.store().manifest().name,
        .root = handle->workspace.store().root(),
        .mode = handle->workspace.store().mode(),
        .journal_sequence = handle->workspace.sequence(),
        .active_asset_count = handle->workspace.list_working_assets().size(),
        .transactions_since_autosave = 0,
        .autosave_healthy = true,
        .autosave_error = {},
    };
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->projects.contains(project_id)) return Result<ProjectSummary>::Error(app_status(
        ErrorCode::kInvalidArgument, "project is already open: " + project_id,
        "project_id", "Reuse or close the existing project handle."));
    impl_->projects.emplace(project_id, std::move(handle));
    return Result<ProjectSummary>::Ok(std::move(summary));
}

Status OpenOceanEngine::close_project(const std::string& project_id) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->projects.find(project_id);
    if (found == impl_->projects.end()) return app_status(
        ErrorCode::kFileNotFound, "project is not open: " + project_id,
        "project_id", "Open the project before closing it.");
    for (const auto& [unused, session] : impl_->sessions) {
        (void)unused;
        if (session.project_binding.has_value() && session.project_binding->project_id == project_id) {
            return app_status(ErrorCode::kInvalidArgument, "project still has bound sessions",
                              "project_id", "Close bound sessions before closing the project.");
        }
    }
    impl_->projects.erase(found);
    return Status::Ok();
}

Result<ProjectSummary> OpenOceanEngine::project_status(const std::string& project_id) const {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) return Result<ProjectSummary>::Error(app_status(
            ErrorCode::kFileNotFound, "project is not open: " + project_id,
            "project_id", "Open the project before querying it."));
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return Result<ProjectSummary>::Ok(ProjectSummary{
        .project_id = project_id,
        .name = handle->workspace.store().manifest().name,
        .root = handle->workspace.store().root(),
        .mode = handle->workspace.store().mode(),
        .journal_sequence = handle->workspace.sequence(),
        .active_asset_count = handle->workspace.list_working_assets().size(),
        .transactions_since_autosave = handle->transactions_since_autosave,
        .autosave_healthy = handle->autosave_healthy,
        .autosave_error = handle->autosave_error,
    });
}

Result<std::vector<project::WorkingAssetSummary>>
OpenOceanEngine::list_blueprint_assets(const std::string& project_id,
                                       bool include_deleted) const {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) {
            return Result<std::vector<project::WorkingAssetSummary>>::Error(app_status(
                ErrorCode::kFileNotFound, "project is not open: " + project_id,
                "project_id", "Open the project before listing assets."));
        }
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return Result<std::vector<project::WorkingAssetSummary>>::Ok(
        handle->workspace.list_working_assets(include_deleted));
}

Result<project::BlueprintAsset> OpenOceanEngine::get_blueprint_asset(
    const std::string& project_id,
    const project::AssetId& asset_id) const {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) {
            return Result<project::BlueprintAsset>::Error(app_status(
                ErrorCode::kFileNotFound,
                "project is not open: " + project_id,
                "project_id",
                "Open the project before reading assets."));
        }
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return handle->workspace.load_working_asset(asset_id);
}

Result<project::TransactionResult> OpenOceanEngine::create_blueprint_asset(
    const std::string& project_id,
    project::BlueprintAsset asset,
    fs::path relative_path,
    std::string author,
    std::optional<std::uint64_t> expected_sequence) {
    auto transaction_id = project::AssetId::generate();
    if (!transaction_id.ok()) {
        return Result<project::TransactionResult>::Error(transaction_id.status());
    }
    project::BlueprintTransaction transaction;
    transaction.transaction_id = std::move(transaction_id).value();
    transaction.author = std::move(author);
    transaction.expected_sequence = expected_sequence;
    project::AssetCommand command;
    command.kind = project::AssetCommandKind::kCreate;
    command.asset_id = asset.asset_id;
    command.relative_path = std::move(relative_path);
    command.asset = std::move(asset);
    transaction.commands.push_back(std::move(command));
    return apply_blueprint_transaction(project_id, std::move(transaction));
}

Result<project::TransactionResult> OpenOceanEngine::rename_blueprint_asset(
    const std::string& project_id,
    const project::AssetId& asset_id,
    std::string display_name,
    fs::path relative_path,
    std::string author,
    std::optional<std::uint64_t> expected_revision) {
    auto transaction_id = project::AssetId::generate();
    if (!transaction_id.ok()) {
        return Result<project::TransactionResult>::Error(transaction_id.status());
    }
    project::BlueprintTransaction transaction;
    transaction.transaction_id = std::move(transaction_id).value();
    transaction.author = std::move(author);
    project::AssetCommand command;
    command.kind = project::AssetCommandKind::kRename;
    command.asset_id = asset_id;
    command.expected_revision = expected_revision;
    command.display_name = std::move(display_name);
    command.relative_path = std::move(relative_path);
    transaction.commands.push_back(std::move(command));
    return apply_blueprint_transaction(project_id, std::move(transaction));
}

Result<project::TransactionResult> OpenOceanEngine::delete_blueprint_asset(
    const std::string& project_id,
    const project::AssetId& asset_id,
    std::string author,
    std::optional<std::uint64_t> expected_revision) {
    auto transaction_id = project::AssetId::generate();
    if (!transaction_id.ok()) {
        return Result<project::TransactionResult>::Error(transaction_id.status());
    }
    project::BlueprintTransaction transaction;
    transaction.transaction_id = std::move(transaction_id).value();
    transaction.author = std::move(author);
    project::AssetCommand command;
    command.kind = project::AssetCommandKind::kDelete;
    command.asset_id = asset_id;
    command.expected_revision = expected_revision;
    transaction.commands.push_back(std::move(command));
    return apply_blueprint_transaction(project_id, std::move(transaction));
}

Result<project::TransactionResult> OpenOceanEngine::restore_blueprint_asset(
    const std::string& project_id,
    const project::AssetId& asset_id,
    std::string author) {
    auto transaction_id = project::AssetId::generate();
    if (!transaction_id.ok()) {
        return Result<project::TransactionResult>::Error(transaction_id.status());
    }
    project::BlueprintTransaction transaction;
    transaction.transaction_id = std::move(transaction_id).value();
    transaction.author = std::move(author);
    project::AssetCommand command;
    command.kind = project::AssetCommandKind::kRestore;
    command.asset_id = asset_id;
    transaction.commands.push_back(std::move(command));
    return apply_blueprint_transaction(project_id, std::move(transaction));
}

Result<project::TransactionResult>
OpenOceanEngine::update_blueprint_language_contract(
    const std::string& project_id,
    const project::AssetId& asset_id,
    blueprint::BlueprintLanguageContract language,
    std::string author,
    std::optional<std::uint64_t> expected_revision) {
    auto asset = get_blueprint_asset(project_id, asset_id);
    if (!asset.ok()) return Result<project::TransactionResult>::Error(asset.status());
    asset.value().language = std::move(language);
    auto valid = asset.value().validate();
    if (!valid.ok()) return Result<project::TransactionResult>::Error(valid);
    auto transaction_id = project::AssetId::generate();
    if (!transaction_id.ok()) {
        return Result<project::TransactionResult>::Error(transaction_id.status());
    }
    project::BlueprintTransaction transaction;
    transaction.transaction_id = std::move(transaction_id).value();
    transaction.author = std::move(author);
    project::AssetCommand command;
    command.kind = project::AssetCommandKind::kReplaceDocument;
    command.asset_id = asset_id;
    command.expected_revision = expected_revision;
    command.asset = std::move(asset).value();
    transaction.commands.push_back(std::move(command));
    return apply_blueprint_transaction(project_id, std::move(transaction));
}

Result<project::TransactionResult> OpenOceanEngine::apply_blueprint_transaction(
    const std::string& project_id, project::BlueprintTransaction transaction) {
    std::shared_ptr<Impl::ProjectHandle> handle;
    std::vector<project::AssetId> affected;
    affected.reserve(transaction.commands.size());
    for (const auto& command : transaction.commands) affected.push_back(command.asset_id);
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) return Result<project::TransactionResult>::Error(
            app_status(ErrorCode::kFileNotFound, "project is not open: " + project_id,
                       "project_id", "Open the project before applying transactions."));
        handle = found->second;
        for (auto& [unused, session] : impl_->sessions) {
            (void)unused;
            if (!session.project_binding.has_value() ||
                session.project_binding->project_id != project_id ||
                std::find(affected.begin(), affected.end(), session.project_binding->asset_id) == affected.end()) continue;
            if (running(session.summary.lifecycle) ||
                session.summary.lifecycle == SessionLifecycle::kPaused ||
                session.transaction_in_progress) {
                return Result<project::TransactionResult>::Error(app_status(
                    ErrorCode::kInvalidArgument, "project asset has active session work",
                    "session.lifecycle", "Finish or cancel runs before editing the asset."));
            }
        }
        for (auto& [unused, session] : impl_->sessions) {
            (void)unused;
            if (session.project_binding.has_value() && session.project_binding->project_id == project_id &&
                std::find(affected.begin(), affected.end(), session.project_binding->asset_id) != affected.end())
                session.transaction_in_progress = true;
        }
    }

    Result<project::TransactionResult> result = [&] {
        std::lock_guard<std::mutex> project_lock(handle->mutex);
        auto applied = handle->workspace.apply(std::move(transaction));
        if (applied.ok()) impl_->maybe_autosave_locked(*handle, applied.value().affected_assets);
        return applied;
    }();
    std::map<project::AssetId, blueprint::BlueprintDocument> refreshed;
    if (result.ok()) {
        std::lock_guard<std::mutex> project_lock(handle->mutex);
        for (const auto& asset_id : result.value().affected_assets) {
            auto asset = handle->workspace.load_working_asset(asset_id);
            if (asset.ok()) refreshed.emplace(asset_id, std::move(asset).value().document);
        }
    }
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        for (auto& [unused, session] : impl_->sessions) {
            (void)unused;
            if (!session.project_binding.has_value() ||
                session.project_binding->project_id != project_id ||
                std::find(affected.begin(), affected.end(), session.project_binding->asset_id) == affected.end()) continue;
            session.transaction_in_progress = false;
            const auto document = refreshed.find(session.project_binding->asset_id);
            if (document == refreshed.end()) continue;
            session.document = document->second;
            session.summary.graph_id = session.document.graph.id;
            session.summary.graph_revision = session.document.revision;
            session.project_binding->loaded_revision = session.document.revision;
            session.project_binding->loaded_digest = session.document.content_digest;
        }
    }
    return result;
}

Result<project::TransactionResult> OpenOceanEngine::undo_project_transaction(
    const std::string& project_id, std::string author) {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) return Result<project::TransactionResult>::Error(
            app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                       "Open the project before Undo."));
        for (const auto& [unused, session] : impl_->sessions) {
            (void)unused;
            if (session.project_binding.has_value() && session.project_binding->project_id == project_id &&
                (running(session.summary.lifecycle) || session.summary.lifecycle == SessionLifecycle::kPaused)) {
                return Result<project::TransactionResult>::Error(app_status(
                    ErrorCode::kInvalidArgument, "project has active session work",
                    "session.lifecycle", "Finish or cancel runs before Undo."));
            }
        }
        handle = found->second;
    }
    project::TransactionResult output;
    std::map<project::AssetId, blueprint::BlueprintDocument> refreshed;
    {
        std::lock_guard<std::mutex> project_lock(handle->mutex);
        auto result = handle->workspace.undo(std::move(author));
        if (result.is_error()) return result;
        output = result.value();
        impl_->maybe_autosave_locked(*handle, output.affected_assets);
        for (const auto& asset_id : output.affected_assets) {
            auto asset = handle->workspace.load_working_asset(asset_id);
            if (asset.ok()) refreshed.emplace(asset_id, std::move(asset).value().document);
        }
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    for (auto& [unused, session] : impl_->sessions) {
        (void)unused;
        if (!session.project_binding.has_value() || session.project_binding->project_id != project_id) continue;
        const auto value = refreshed.find(session.project_binding->asset_id);
        if (value == refreshed.end()) continue;
        session.document = value->second;
        session.summary.graph_id = session.document.graph.id;
        session.summary.graph_revision = session.document.revision;
        session.project_binding->loaded_revision = session.document.revision;
        session.project_binding->loaded_digest = session.document.content_digest;
    }
    return Result<project::TransactionResult>::Ok(std::move(output));
}

Result<project::TransactionResult> OpenOceanEngine::redo_project_transaction(
    const std::string& project_id, std::string author) {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) return Result<project::TransactionResult>::Error(
            app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                       "Open the project before Redo."));
        for (const auto& [unused, session] : impl_->sessions) {
            (void)unused;
            if (session.project_binding.has_value() && session.project_binding->project_id == project_id &&
                (running(session.summary.lifecycle) || session.summary.lifecycle == SessionLifecycle::kPaused)) {
                return Result<project::TransactionResult>::Error(app_status(
                    ErrorCode::kInvalidArgument, "project has active session work",
                    "session.lifecycle", "Finish or cancel runs before Redo."));
            }
        }
        handle = found->second;
    }
    project::TransactionResult output;
    std::map<project::AssetId, blueprint::BlueprintDocument> refreshed;
    {
        std::lock_guard<std::mutex> project_lock(handle->mutex);
        auto result = handle->workspace.redo(std::move(author));
        if (result.is_error()) return result;
        output = result.value();
        impl_->maybe_autosave_locked(*handle, output.affected_assets);
        for (const auto& asset_id : output.affected_assets) {
            auto asset = handle->workspace.load_working_asset(asset_id);
            if (asset.ok()) refreshed.emplace(asset_id, std::move(asset).value().document);
        }
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    for (auto& [unused, session] : impl_->sessions) {
        (void)unused;
        if (!session.project_binding.has_value() || session.project_binding->project_id != project_id) continue;
        const auto value = refreshed.find(session.project_binding->asset_id);
        if (value == refreshed.end()) continue;
        session.document = value->second;
        session.summary.graph_id = session.document.graph.id;
        session.summary.graph_revision = session.document.revision;
        session.project_binding->loaded_revision = session.document.revision;
        session.project_binding->loaded_digest = session.document.content_digest;
    }
    return Result<project::TransactionResult>::Ok(std::move(output));
}

Result<std::vector<project::TransactionRecord>> OpenOceanEngine::project_history(
    const std::string& project_id) const {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) return Result<std::vector<project::TransactionRecord>>::Error(
            app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                       "Open the project before reading history."));
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return Result<std::vector<project::TransactionRecord>>::Ok(handle->workspace.history());
}

Status OpenOceanEngine::bind_session_to_asset(const std::string& session_id,
                                              const std::string& project_id,
                                              const project::AssetId& asset_id) {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) return app_status(
            ErrorCode::kFileNotFound, "project is not open", "project_id",
            "Open the project before binding sessions.");
        handle = found->second;
    }
    blueprint::BlueprintDocument document;
    {
        std::lock_guard<std::mutex> project_lock(handle->mutex);
        auto asset = handle->workspace.load_working_asset(asset_id);
        if (asset.is_error()) return asset.status();
        document = std::move(asset).value().document;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto session = impl_->sessions.find(session_id);
    if (session == impl_->sessions.end()) return app_status(
        ErrorCode::kInvalidArgument, "session does not exist", "session_id",
        "Create a session before binding a project asset.");
    if (running(session->second.summary.lifecycle) ||
        session->second.summary.lifecycle == SessionLifecycle::kPaused) {
        return app_status(ErrorCode::kInvalidArgument, "session has active work",
                          "session.lifecycle", "Finish or cancel runs before rebinding.");
    }
    session->second.document = document;
    session->second.summary.graph_id = document.graph.id;
    session->second.summary.graph_revision = document.revision;
    session->second.project_binding = Impl::ProjectBinding{
        .project_id = project_id,
        .asset_id = asset_id,
        .loaded_revision = document.revision,
        .loaded_digest = document.content_digest,
    };
    return Status::Ok();
}

Status OpenOceanEngine::save_project_checkpoint(const std::string& project_id) {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) return app_status(
            ErrorCode::kFileNotFound, "project is not open", "project_id",
            "Open the project before saving checkpoints.");
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return handle->workspace.save_checkpoint();
}

Result<project::RecoveryCandidate> OpenOceanEngine::autosave_blueprint_asset(
    const std::string& project_id, const project::AssetId& asset_id) {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) return Result<project::RecoveryCandidate>::Error(
            app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                       "Open the project before autosave."));
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return handle->workspace.autosave(asset_id);
}

Result<std::vector<project::RecoveryCandidate>>
OpenOceanEngine::project_recovery_candidates(const std::string& project_id) const {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) return Result<std::vector<project::RecoveryCandidate>>::Error(
            app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                       "Open the project before listing recovery candidates."));
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return handle->workspace.recovery_candidates();
}

Result<project::TransactionResult> OpenOceanEngine::recover_blueprint_asset(
    const std::string& project_id, const project::AssetId& candidate_id,
    std::string author) {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) return Result<project::TransactionResult>::Error(
            app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                       "Open the project before recovery."));
        handle = found->second;
    }
    project::TransactionResult output;
    std::map<project::AssetId, blueprint::BlueprintDocument> refreshed;
    {
        std::lock_guard<std::mutex> project_lock(handle->mutex);
        auto result = handle->workspace.recover(candidate_id, std::move(author));
        if (result.is_error()) return result;
        output = result.value();
        impl_->maybe_autosave_locked(*handle, output.affected_assets);
        for (const auto& asset_id : output.affected_assets) {
            auto asset = handle->workspace.load_working_asset(asset_id);
            if (asset.ok()) refreshed.emplace(asset_id, std::move(asset).value().document);
        }
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    for (auto& [unused, session] : impl_->sessions) {
        (void)unused;
        if (!session.project_binding.has_value() ||
            session.project_binding->project_id != project_id) continue;
        const auto value = refreshed.find(session.project_binding->asset_id);
        if (value == refreshed.end()) continue;
        session.document = value->second;
        session.summary.graph_id = session.document.graph.id;
        session.summary.graph_revision = session.document.revision;
        session.project_binding->loaded_revision = session.document.revision;
        session.project_binding->loaded_digest = session.document.content_digest;
    }
    return Result<project::TransactionResult>::Ok(std::move(output));
}

Status OpenOceanEngine::discard_project_recovery_candidate(
    const std::string& project_id, const project::AssetId& candidate_id) {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) return app_status(
            ErrorCode::kFileNotFound, "project is not open", "project_id",
            "Open the project before discarding recovery data.");
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return handle->workspace.discard_recovery_candidate(candidate_id);
}

Result<std::size_t> OpenOceanEngine::empty_project_trash(
    const std::string& project_id) {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) return Result<std::size_t>::Error(app_status(
            ErrorCode::kFileNotFound, "project is not open", "project_id",
            "Open the project before emptying its trash."));
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return handle->workspace.empty_trash();
}

Result<project::BlueprintDiff> OpenOceanEngine::diff_blueprint_assets(
    const std::string& project_id, const project::AssetId& before,
    const project::AssetId& after) const {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) return Result<project::BlueprintDiff>::Error(
            app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                       "Open the project before diffing assets."));
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    auto left = handle->workspace.load_working_asset(before);
    if (left.is_error()) return Result<project::BlueprintDiff>::Error(left.status());
    auto right = handle->workspace.load_working_asset(after);
    if (right.is_error()) return Result<project::BlueprintDiff>::Error(right.status());
    const auto summaries = handle->workspace.list_working_assets();
    const auto path_for = [&](const project::AssetId& asset_id) {
        const auto found = std::find_if(summaries.begin(), summaries.end(),
            [&](const auto& summary) { return summary.asset_id == asset_id; });
        return found == summaries.end() ? std::string{} : found->relative_path;
    };
    return project::diff_blueprint_assets(left.value(), path_for(before),
                                          right.value(), path_for(after));
}

Status OpenOceanEngine::set_graph_json(const std::string& session_id,
                                       std::string_view graph_json) {
    auto graph = parse_graph_json(graph_json);
    if (graph.is_error()) return graph.status();

    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->sessions.find(session_id);
    if (it == impl_->sessions.end()) {
        return app_status(ErrorCode::kInvalidArgument,
                          "session does not exist: " + session_id,
                          "session_id",
                          "Create a session before setting its graph.");
    }
    if (running(it->second.summary.lifecycle) ||
        it->second.summary.lifecycle == SessionLifecycle::kPaused) {
        return app_status(ErrorCode::kInvalidArgument,
                          "cannot modify graph while the session is running",
                          "session.lifecycle",
                          "Pause, cancel or wait for the active run before editing.");
    }
    if (it->second.project_binding.has_value()) {
        return app_status(ErrorCode::kInvalidArgument,
                          "project-bound session graph must be changed by transaction",
                          "session.project_binding",
                          "Use apply_graph_patch so the change enters the project journal.");
    }
    auto candidate = it->second.document;
    candidate.graph = std::move(graph).value();
    candidate.node_payloads.clear();
    candidate.parameters.clear();
    auto status = candidate.validate();
    if (!status.ok()) return status;
    status = impl_->validate_edit(candidate.graph);
    if (!status.ok()) return status;
    status = candidate.refresh_content_digest();
    if (!status.ok()) return status;
    if (candidate.content_digest == it->second.document.content_digest) return Status::Ok();
    candidate.revision = it->second.document.revision + 1U;
    it->second.document = std::move(candidate);
    it->second.summary.graph_id = it->second.document.graph.id;
    it->second.summary.graph_revision = it->second.document.revision;
    return Status::Ok();
}

Result<std::string> OpenOceanEngine::export_graph_json(const std::string& session_id) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto it = impl_->sessions.find(session_id);
    if (it == impl_->sessions.end()) {
        return Result<std::string>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "session does not exist: " + session_id,
            "session_id",
            "Create a session before exporting its graph."));
    }
    return Result<std::string>::Ok(it->second.document.graph.to_json());
}

Status OpenOceanEngine::set_blueprint_document_json(
    const std::string& session_id,
    std::string_view document_json) {
    auto document = blueprint::BlueprintDocument::from_json(document_json);
    if (document.is_error()) return document.status();

    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->sessions.find(session_id);
    if (it == impl_->sessions.end()) {
        return app_status(ErrorCode::kInvalidArgument,
                          "session does not exist: " + session_id,
                          "session_id",
                          "Create a session before setting its Blueprint document.");
    }
    if (running(it->second.summary.lifecycle) ||
        it->second.summary.lifecycle == SessionLifecycle::kPaused) {
        return app_status(ErrorCode::kInvalidArgument,
                          "cannot modify Blueprint document while the session is running",
                          "session.lifecycle",
                          "Pause, cancel or wait for the active run before editing.");
    }
    if (it->second.project_binding.has_value()) {
        return app_status(ErrorCode::kInvalidArgument,
                          "project-bound document cannot be replaced outside a transaction",
                          "session.project_binding",
                          "Use a replace_document project transaction.");
    }
    auto valid = impl_->validate_edit(document.value().graph);
    if (!valid.ok()) return valid;
    it->second.document = std::move(document).value();
    it->second.summary.graph_id = it->second.document.graph.id;
    it->second.summary.graph_revision = it->second.document.revision;
    return Status::Ok();
}

Result<std::string> OpenOceanEngine::export_blueprint_document_json(
    const std::string& session_id) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto it = impl_->sessions.find(session_id);
    if (it == impl_->sessions.end()) {
        return Result<std::string>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "session does not exist: " + session_id,
            "session_id",
            "Create a session before exporting its Blueprint document."));
    }
    return Result<std::string>::Ok(it->second.document.to_json());
}

Status OpenOceanEngine::apply_graph_patch(const std::string& session_id,
                                          const GraphPatch& patch) {
    std::optional<Impl::ProjectBinding> binding;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        auto it = impl_->sessions.find(session_id);
        if (it == impl_->sessions.end()) {
            return app_status(ErrorCode::kInvalidArgument,
                              "session does not exist: " + session_id,
                              "session_id",
                              "Create a session before patching its graph.");
        }
        binding = it->second.project_binding;
        if (!binding.has_value()) return impl_->apply_patch_locked(it->second, patch);
    }
    auto transaction_id = project::AssetId::generate();
    if (transaction_id.is_error()) return transaction_id.status();
    project::BlueprintTransaction transaction;
    transaction.transaction_id = std::move(transaction_id).value();
    transaction.author = "engine:" + session_id;
    project::AssetCommand command;
    command.kind = project::AssetCommandKind::kApplyGraphPatch;
    command.asset_id = binding->asset_id;
    command.expected_revision = binding->loaded_revision;
    command.patch = patch;
    transaction.commands.push_back(std::move(command));
    auto applied = apply_blueprint_transaction(binding->project_id, std::move(transaction));
    return applied.ok() ? Status::Ok() : applied.status();
}

Status OpenOceanEngine::set_graph_execution_model(
    const std::string& session_id,
    blueprint::GraphExecutionModel model,
    std::optional<std::uint64_t> expected_revision) {
    GraphPatch patch;
    patch.expected_revision = expected_revision;
    GraphPatchOperation operation;
    operation.kind = GraphPatchKind::kSetExecutionModel;
    operation.execution_model = model;
    patch.operations.push_back(std::move(operation));
    return apply_graph_patch(session_id, patch);
}

api::RunnerResult OpenOceanEngine::validate_graph(const std::string& session_id) const {
    blueprint::BlueprintDocument document;
    std::unordered_map<std::string, runtime::RunContext::DataPayload> payloads;
    std::optional<Impl::ProjectBinding> binding;
    std::shared_ptr<Impl::ProjectHandle> project_handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto it = impl_->sessions.find(session_id);
        if (it == impl_->sessions.end()) {
            return invalid_runner_result("session does not exist: " + session_id, "session_id");
        }
        document = it->second.document;
        payloads = runtime_payloads(document);
        binding = it->second.project_binding;
        if (binding.has_value()) {
            const auto project = impl_->projects.find(binding->project_id);
            if (project != impl_->projects.end()) project_handle = project->second;
        }
    }

    std::vector<Impl::PreparedComposite> composites;
    auto composite_status = impl_->resolve_composite_nodes(
        document.graph, composites);
    if (!composite_status.ok()) {
        return invalid_runner_result(composite_status.message(),
                                     "graph.nodes[].plugin_id");
    }
    if (!composites.empty()) {
        auto refreshed = document.refresh_content_digest();
        if (!refreshed.ok()) {
            return invalid_runner_result(refreshed.message(),
                                         "blueprint_document.content_digest");
        }
    }

    auto socket_diagnostics = impl_->validate_socket_graph(document.graph, payloads);
    if (!socket_diagnostics.empty()) {
        api::RunnerResult result;
        result.stage = api::RunnerStage::kRequestValidation;
        result.status = api::RunnerStatus::kInvalidRequest;
        result.diagnostics = std::move(socket_diagnostics);
        return result;
    }

    api::RunnerRequest request;
    request.blueprint_document = std::move(document);
    auto catalog = impl_->build_compile_catalog();
    if (catalog.is_error()) {
        return invalid_runner_result(catalog.status().message(), "compile_catalog");
    }
    request.compile_options = catalog.value().options;
    request.compile_options.plan_id_prefix = "app-validate";
    auto catalog_value = std::move(catalog).value();
    if (!binding.has_value() && !composites.empty()) {
        compiler::GraphCompiler graph_compiler(catalog_value.types);
        auto compiled = graph_compiler.compile(
            *request.blueprint_document, request.compile_options);
        if (!compiled.ok() || !compiled.plan.has_value()) {
            api::RunnerResult failed;
            failed.stage = api::RunnerStage::kCompile;
            failed.status = api::RunnerStatus::kCompileFailed;
            failed.diagnostics = std::move(compiled.diagnostics);
            return failed;
        }
        request.precompiled_plan = std::move(*compiled.plan);
    }
    if (binding.has_value()) {
        if (!project_handle) {
            return invalid_runner_result("bound project is not open", "project_id");
        }
        std::lock_guard<std::mutex> project_lock(project_handle->mutex);
        auto root = project_handle->workspace.load_working_asset(binding->asset_id);
        if (!root.ok()) return invalid_runner_result(root.status().message(), "asset_id");
        compiler::BlueprintProgramCompiler program_compiler(catalog_value.types);
        auto compile_root = std::move(root).value();
        compile_root.document = *request.blueprint_document;
        std::set<std::string> external_call_targets;
        for (const auto& prepared : composites) {
            external_call_targets.insert(
                prepared.package.root_asset.asset_id.value());
        }
        auto program = impl_->compile_working_project(program_compiler,
            compile_root, project_handle->workspace, request.compile_options, external_call_targets);
        if (!program.ok() || !program.plan.has_value()) {
            api::RunnerResult failed;
            failed.stage = api::RunnerStage::kCompile;
            failed.status = api::RunnerStatus::kCompileFailed;
            failed.diagnostics = std::move(program.diagnostics);
            return failed;
        }
        request.precompiled_plan = std::move(*program.plan);
    }
    if (!composites.empty()) {
        if (!request.precompiled_plan.has_value()) {
            return invalid_runner_result(
                "composite package requires a precompiled execution plan",
                "execution_plan");
        }
        auto attached = impl_->attach_composite_programs(
            *request.precompiled_plan, composites, catalog_value.types,
            request.compile_options);
        if (!attached.ok()) {
            return invalid_runner_result(attached.message(),
                                         "language.composite_call_sites");
        }
    }
    api::Runner runner(std::move(catalog_value.types));
    return runner.compile(request);
}

api::RunnerResult OpenOceanEngine::validate_blueprint_asset(
    const std::string& project_id, const project::AssetId& asset_id) {
    auto generated = project::AssetId::generate();
    if (!generated.ok()) return invalid_runner_result(generated.status().message(), "session_id");
    const auto session_id = "pbe05.validate." + generated.value().value();
    auto created = create_session(session_id);
    if (!created.ok()) return invalid_runner_result(created.status().message(), "session_id");
    auto bound = bind_session_to_asset(session_id, project_id, asset_id);
    if (!bound.ok()) {
        (void)close_session(session_id);
        return invalid_runner_result(bound.message(), "asset_id");
    }
    auto result = validate_graph(session_id);
    (void)close_session(session_id);
    return result;
}

Result<EngineRunStatus> OpenOceanEngine::run_blueprint_asset(
    const std::string& project_id, const project::AssetId& asset_id,
    RunOptions options) {
    auto generated = project::AssetId::generate();
    if (!generated.ok()) return Result<EngineRunStatus>::Error(generated.status());
    const auto session_id = "pbe05.run." + generated.value().value();
    auto created = create_session(session_id);
    if (!created.ok()) return Result<EngineRunStatus>::Error(created.status());
    auto bound = bind_session_to_asset(session_id, project_id, asset_id);
    if (!bound.ok()) {
        (void)close_session(session_id);
        return Result<EngineRunStatus>::Error(bound);
    }
    auto result = run_blocking(session_id, std::move(options));
    (void)close_session(session_id);
    return result;
}

Result<blueprint::FunctionSignature> OpenOceanEngine::inspect_function_signature(
    const std::string& project_id, const project::AssetId& asset_id) const {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) return Result<blueprint::FunctionSignature>::Error(
            app_status(ErrorCode::kFileNotFound, "project is not open", "project_id", "Open the project first."));
        handle = found->second;
    }
    std::lock_guard<std::mutex> lock(handle->mutex);
    auto asset = handle->workspace.load_working_asset(asset_id);
    if (!asset.ok()) return Result<blueprint::FunctionSignature>::Error(asset.status());
    if (asset.value().asset_type != "function_blueprint") {
        return Result<blueprint::FunctionSignature>::Error(app_status(
            ErrorCode::kTypeMismatch, "asset is not a function blueprint", "asset_type",
            "Select a function_blueprint asset."));
    }
    return Result<blueprint::FunctionSignature>::Ok(asset.value().language.callable);
}

Result<std::vector<blueprint::InterfaceBindingSpec>>
OpenOceanEngine::list_interface_bindings(
    const std::string& project_id, const project::AssetId& asset_id) const {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->projects.find(project_id);
        if (found == impl_->projects.end()) {
            return Result<std::vector<blueprint::InterfaceBindingSpec>>::Error(
                app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                           "Open the project first."));
        }
        handle = found->second;
    }
    std::lock_guard<std::mutex> lock(handle->mutex);
    auto asset = handle->workspace.load_working_asset(asset_id);
    if (!asset.ok()) return Result<std::vector<blueprint::InterfaceBindingSpec>>::Error(
        asset.status());
    return Result<std::vector<blueprint::InterfaceBindingSpec>>::Ok(
        asset.value().language.interface_bindings);
}

Result<LanguageProgramStatus> OpenOceanEngine::language_program_status(
    const std::string& run_id) const {
    auto status = run_status(run_id);
    if (!status.ok()) return Result<LanguageProgramStatus>::Error(status.status());
    if (status.value().snapshot_path.empty()) return Result<LanguageProgramStatus>::Error(
        app_status(ErrorCode::kFileNotFound, "run has no RunSnapshot", "run_id",
                   "Wait for the run to publish its snapshot."));
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(status.value().snapshot_path);
    if (!snapshot.ok()) return Result<LanguageProgramStatus>::Error(snapshot.status());
    LanguageProgramStatus value;
    value.run_id = run_id;
    const auto& attributes = snapshot.value().attributes;
    if (const auto it = attributes.find("language.root_asset_id"); it != attributes.end())
        value.root_asset_id = it->second;
    if (const auto it = attributes.find("language.program_digest"); it != attributes.end())
        value.program_digest = it->second;
    try {
        if (const auto it = attributes.find("language.callable_count"); it != attributes.end())
            value.callable_count = static_cast<std::size_t>(std::stoull(it->second));
        if (const auto it = attributes.find("language.interface_binding_count");
            it != attributes.end())
            value.interface_binding_count = static_cast<std::size_t>(std::stoull(it->second));
    } catch (const std::exception&) {
        return Result<LanguageProgramStatus>::Error(app_status(
            ErrorCode::kCacheCorrupt, "RunSnapshot language counters are malformed",
            "snapshot.attributes", "Regenerate the RunSnapshot."));
    }
    return Result<LanguageProgramStatus>::Ok(std::move(value));
}

Result<std::vector<BlueprintNodeTemplate>>
OpenOceanEngine::list_blueprint_node_templates() const {
    auto templates = impl_->list_templates();
    if (templates.ok()) {
        for (auto& item : templates.value()) {
            if (item.plugin_id == "openocean.language") {
                item.category = "language";
            } else if (item.plugin_id == "openocean.builtin") {
                item.category = "compatibility";
            }
        }
    }
    return templates;
}

Result<std::vector<AdapterRecommendation>> OpenOceanEngine::recommend_adapters(
    const std::string& source_schema_id,
    const std::string& target_schema_id) const {
    if (source_schema_id.empty() || target_schema_id.empty() ||
        source_schema_id.find('\0') != std::string::npos ||
        target_schema_id.find('\0') != std::string::npos) {
        return Result<std::vector<AdapterRecommendation>>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "source_schema_id and target_schema_id are required",
            "schema_id",
            "Select a source and target field socket before requesting adapters."));
    }
    auto templates = list_blueprint_node_templates();
    if (templates.is_error()) {
        return Result<std::vector<AdapterRecommendation>>::Error(templates.status());
    }
    std::vector<AdapterRecommendation> out;
    for (const auto& item : templates.value()) {
        if (item.node_role != "adapter" ||
            item.adapter_source_schema_id != source_schema_id ||
            item.adapter_target_schema_id != target_schema_id) {
            continue;
        }
        out.push_back(AdapterRecommendation{
            item.node_template_id,
            item.plugin_id,
            item.plugin_version,
            item.manifest_node_id,
            item.display_name,
            item.adapter_source_schema_id,
            item.adapter_target_schema_id,
            item.adapter_lossless,
            item.adapter_deterministic,
            item.adapter_stateful,
            item.adapter_streaming,
        });
    }
    std::sort(out.begin(), out.end(), [](const auto& lhs, const auto& rhs) {
        if (lhs.lossless != rhs.lossless) return lhs.lossless > rhs.lossless;
        if (lhs.deterministic != rhs.deterministic) return lhs.deterministic > rhs.deterministic;
        if (lhs.stateful != rhs.stateful) return lhs.stateful < rhs.stateful;
        return lhs.node_template_id < rhs.node_template_id;
    });
    return Result<std::vector<AdapterRecommendation>>::Ok(std::move(out));
}

Result<std::vector<BlueprintNodeTemplate>>
OpenOceanEngine::list_blueprint_node_templates(const std::string& project_id) const {
    auto templates = impl_->list_templates();
    if (!templates.ok()) return templates;
    auto assets = list_blueprint_assets(project_id, false);
    if (!assets.ok()) {
        return Result<std::vector<BlueprintNodeTemplate>>::Error(assets.status());
    }
    for (const auto& summary : assets.value()) {
        auto asset = get_blueprint_asset(project_id, summary.asset_id);
        if (!asset.ok()) {
            return Result<std::vector<BlueprintNodeTemplate>>::Error(asset.status());
        }
        if (asset.value().asset_type == "function_blueprint") {
            BlueprintNodeTemplate node;
            node.node_template_id = "language.asset." + summary.asset_id.value() + ".call";
            node.manifest_node_id = "Language.Call";
            node.display_name = "Call " + asset.value().display_name;
            node.plugin_display_name = "OpenOcean Blueprint Project";
            node.plugin_id = "openocean.language";
            node.plugin_version = "1";
            node.abi_version = "pbe05";
            node.language_node_kind = "call";
            node.target_asset_id = summary.asset_id.value();
            for (const auto& parameter : asset.value().language.callable.parameters) {
                BlueprintSocketDescriptor socket;
                socket.node_template_id = node.node_template_id;
                socket.pin_id = parameter.id;
                socket.field_path = "value";
                socket.socket_id = socket_id(socket.pin_id, socket.field_path);
                socket.direction = parameter.direction ==
                    blueprint::FunctionParameterDirection::kInput
                    ? SocketDirection::kInput : SocketDirection::kOutput;
                socket.schema_id = parameter.schema_id;
                socket.type_id = parameter.type_id;
                socket.value_type = parameter.type_id;
                socket.required = parameter.required;
                socket.widget = default_widget_for_type(parameter.type_id);
                socket.connectable = true;
                socket.group = "Function";
                socket.importance = parameter.required ? "primary" : "normal";
                socket.display_name = parameter.id;
                if (parameter.default_value.has_value()) {
                    socket.default_value = parameter.default_value->dump();
                }
                node.sockets.push_back(std::move(socket));
            }
            templates.value().push_back(std::move(node));
        } else if (asset.value().asset_type == "blueprint_interface") {
            for (const auto& method : asset.value().language.interface_methods) {
                BlueprintNodeTemplate node;
                node.node_template_id = "language.asset." + summary.asset_id.value() +
                                        ".interface." + method.method_id;
                node.manifest_node_id = method.kind == blueprint::InterfaceMethodKind::kEvent
                    ? "Language.EventEmit" : "Language.InterfaceCall";
                node.display_name = asset.value().display_name + "." + method.method_id;
                node.plugin_display_name = "OpenOcean Blueprint Project";
                node.plugin_id = "openocean.language";
                node.plugin_version = "1";
                node.abi_version = "pbe05";
                node.language_node_kind = method.kind == blueprint::InterfaceMethodKind::kEvent
                    ? "event_emit" : "interface_call";
                node.target_asset_id = summary.asset_id.value();
                node.interface_method_id = method.method_id;
                templates.value().push_back(std::move(node));
            }
        }
    }
    return templates;
}

Result<GraphMutationResult> OpenOceanEngine::create_node_from_template(
    const CreateNodeFromTemplateRequest& request) {
    if (request.session_id.empty() || request.template_id.empty()) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kFieldMissing, "session_id and template_id are required",
            "template_id", "Choose an installed node template for an active session."));
    }
    auto templates = list_blueprint_node_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());
    const auto templ_it = std::find_if(templates.value().begin(), templates.value().end(),
        [&](const auto& item) { return item.node_template_id == request.template_id; });
    if (templ_it == templates.value().end() || templ_it->category == "compatibility") {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kPluginNotFound, "node template is not available for product authoring",
            "template_id", "Install the plugin or select a visible plugin template."));
    }
    auto document_text = export_blueprint_document_json(request.session_id);
    if (document_text.is_error()) return Result<GraphMutationResult>::Error(document_text.status());
    auto document = blueprint::BlueprintDocument::from_json(document_text.value());
    if (document.is_error()) return Result<GraphMutationResult>::Error(document.status());

    const auto* previous = request.replace_node_id.empty() ? nullptr :
        document.value().graph.find_node(request.replace_node_id);
    if (!request.replace_node_id.empty()) {
        if (!request.expected_revision.has_value() ||
            *request.expected_revision != document.value().revision) {
            return Result<GraphMutationResult>::Error(app_status(ErrorCode::kInvalidArgument,
                "plugin reference update requires the current asset revision", "expected_revision",
                "Reload the parent asset and explicitly retry this call-site update."));
        }
        if (previous == nullptr) return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "parent call site does not exist", "node_id",
            "Select an existing parent call site."));
    }
    blueprint::Node node;
    node.id = unique_node_id(document.value().graph, templ_it->manifest_node_id);
    node.manifest_node_id = templ_it->manifest_node_id;
    node.display_name = templ_it->display_name;
    node.plugin_id = templ_it->plugin_id;
    node.plugin_version = templ_it->plugin_version;
    node.abi_version = templ_it->abi_version;
    node.contract_version = 1;
    node.activation_mode = blueprint::node_activation_mode_from_string(
        templ_it->activation_mode);
    if (!templ_it->flow_node_kind.empty()) {
        node.control.kind = blueprint::control_node_kind_from_string(
            templ_it->flow_node_kind);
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
    if (previous != nullptr) { node.id = previous->id; node.metadata = previous->metadata; }
    Json default_payload = Json::object();
    for (const auto& socket : templ_it->sockets) {
        auto& pins = socket.direction == SocketDirection::kInput ? node.inputs : node.outputs;
        if (std::none_of(pins.begin(), pins.end(), [&](const auto& pin) {
                return pin.id == socket.pin_id;
            })) {
            auto pin = graph_pin(socket.pin_id,
                socket.direction == SocketDirection::kInput
                    ? blueprint::PinDirection::kInput : blueprint::PinDirection::kOutput,
                socket.schema_id, socket.type_id,
                socket.socket_kind == "exec" ? blueprint::PinKind::kExec
                                               : blueprint::PinKind::kData);
            if (socket.socket_kind == "exec" && !socket.outcome_id.empty()) {
                pin.exec.outcome_id = socket.outcome_id;
                pin.exec.outcome_class = blueprint::exec_outcome_class_from_string(
                    socket.outcome_class);
                pin.exec.terminal_allowed = socket.terminal_allowed;
            }
            pins.push_back(std::move(pin));
        }
        if (socket.direction == SocketDirection::kInput && !socket.default_value.empty()) {
            auto default_status = write_json_path(
                default_payload, socket.field_path, parse_json_or_string(socket.default_value));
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
                old_pin->schema_id != new_pin->schema_id ||
                old_pin->type_id != new_pin->type_id || old_pin->exec != new_pin->exec) {
                return Result<GraphMutationResult>::Error(app_status(ErrorCode::kInvalidArgument,
                    "updated plugin interface is incompatible with connected pin " + pin_id,
                    "edges." + edge.id, "Review this call site and reconnect the changed public interface."));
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
        payload_operation.payload_json = default_payload.dump();
        patch.operations.push_back(std::move(payload_operation));
    }
    const auto status = apply_graph_patch(request.session_id, patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    auto graph = export_graph_json(request.session_id);
    GraphMutationResult result;
    if (previous) result.updated_node_id = node.id;
    else result.created_node_id = node.id;
    result.affected_binding_count = affected_bindings;
    result.graph_json = graph.ok() ? graph.value() : std::string{};
    for (const auto& session : list_sessions()) {
        if (session.session_id == request.session_id) result.session = session;
    }
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> OpenOceanEngine::create_flow_node(
    const CreateFlowNodeRequest& request) {
    if (request.kind == blueprint::ControlNodeKind::kNone ||
        request.kind == blueprint::ControlNodeKind::kUnknown ||
        request.kind == blueprint::ControlNodeKind::kSubWorkflow ||
        request.kind == blueprint::ControlNodeKind::kOptimizer) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "unsupported Framework flow node kind",
            "kind", "Use Entry, Branch, Sequence, ForEach, While, Continue, Break, Phi, or Return."));
    }
    auto document_text = export_blueprint_document_json(request.session_id);
    if (!document_text.ok()) return Result<GraphMutationResult>::Error(document_text.status());
    auto document = blueprint::BlueprintDocument::from_json(document_text.value());
    if (!document.ok()) return Result<GraphMutationResult>::Error(document.status());
    if (document.value().graph.execution_model !=
        blueprint::GraphExecutionModel::kHybridToken) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "flow nodes require an explicitly selected hybrid_token execution model",
            "execution_model",
            "Switch the Blueprint to hybrid_token before adding Framework flow nodes."));
    }
    auto templates = list_blueprint_node_templates();
    if (!templates.ok()) return Result<GraphMutationResult>::Error(templates.status());
    const auto kind_text = std::string(blueprint::to_string(request.kind));
    const auto found = std::find_if(templates.value().begin(), templates.value().end(),
        [&](const auto& item) {
            return item.category == "flow" && item.flow_node_kind == kind_text;
        });
    if (found == templates.value().end()) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kPluginNotFound, "Framework flow node template is unavailable",
            "kind", "Rebuild the Core flow template catalog."));
    }
    return create_node_from_template(CreateNodeFromTemplateRequest{
        request.session_id, found->node_template_id,
        request.position_x, request.position_y});
}

Result<GraphMutationResult> OpenOceanEngine::connect_blueprint_sockets(
    const ConnectBlueprintSocketsRequest& request) {
    auto templates = list_blueprint_node_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());
    auto document_text = export_blueprint_document_json(request.session_id);
    if (document_text.is_error()) return Result<GraphMutationResult>::Error(document_text.status());
    auto document = blueprint::BlueprintDocument::from_json(document_text.value());
    if (document.is_error()) return Result<GraphMutationResult>::Error(document.status());
    const auto* source = document.value().graph.find_node(request.source_node_id);
    const auto* target = document.value().graph.find_node(request.target_node_id);
    if (source == nullptr || target == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kPluginNotFound, "socket endpoint node does not exist", "node_id",
            "Create both nodes before connecting their sockets."));
    }
    const auto* source_socket = find_socket(templates.value(), *source, request.source_pin_id,
                                            request.source_field, SocketDirection::kOutput);
    const auto* target_socket = find_socket(templates.value(), *target, request.target_pin_id,
                                            request.target_field, SocketDirection::kInput);
    if (source_socket == nullptr || target_socket == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "source or target socket is not declared",
            "socket", "Use sockets returned by the node template catalog."));
    }
    if (!source_socket->connectable || !target_socket->connectable ||
        !socket_contracts_compatible(*source_socket, *target_socket)) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kTypeMismatch, "socket value contracts are incompatible", "socket",
            "Insert an explicit adapter plugin between incompatible sockets."));
    }
    if (target_field_already_bound(document.value().graph, request.target_node_id,
                                   request.target_pin_id, request.target_field)) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "target field socket is already connected",
            "target_field", "Remove the existing connection first."));
    }
    const auto edge_id = unique_edge_id(document.value().graph,
        "edge-" + request.source_node_id + "-to-" + request.target_node_id);
    auto edge = make_field_binding_edge(edge_id, request.source_node_id,
        request.source_pin_id, request.target_node_id, request.target_pin_id,
        request.source_field, request.target_field);
    GraphPatch patch;
    patch.expected_revision = document.value().revision;
    GraphPatchOperation operation;
    operation.kind = GraphPatchKind::kAddEdge;
    operation.edge = std::move(edge);
    patch.operations.push_back(std::move(operation));
    auto status = apply_graph_patch(request.session_id, patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    GraphMutationResult result;
    result.created_edge_id = edge_id;
    auto graph = export_graph_json(request.session_id);
    result.graph_json = graph.ok() ? graph.value() : std::string{};
    for (const auto& session : list_sessions()) if (session.session_id == request.session_id) result.session = session;
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> OpenOceanEngine::connect_exec_sockets(
    const ConnectExecSocketsRequest& request) {
    auto document_text = export_blueprint_document_json(request.session_id);
    if (!document_text.ok()) return Result<GraphMutationResult>::Error(document_text.status());
    auto document = blueprint::BlueprintDocument::from_json(document_text.value());
    if (!document.ok()) return Result<GraphMutationResult>::Error(document.status());
    if (document.value().graph.execution_model !=
        blueprint::GraphExecutionModel::kHybridToken) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "exec connections require hybrid_token execution model",
            "execution_model", "Select hybrid_token explicitly before connecting exec sockets."));
    }
    const auto* source = document.value().graph.find_node(request.source_node_id);
    const auto* target = document.value().graph.find_node(request.target_node_id);
    if (source == nullptr || target == nullptr || source == target) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "exec connection endpoints are invalid",
            "node_id", "Connect two distinct existing nodes."));
    }
    const auto* source_pin = source->find_pin(request.source_pin_id);
    const auto* target_pin = target->find_pin(request.target_pin_id);
    if (source_pin == nullptr || target_pin == nullptr ||
        source_pin->direction != blueprint::PinDirection::kOutput ||
        target_pin->direction != blueprint::PinDirection::kInput ||
        source_pin->kind != blueprint::PinKind::kExec ||
        target_pin->kind != blueprint::PinKind::kExec) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kPinTypeMismatch,
            "exec connection requires an exec output and exec input",
            "pin_id", "Use exec sockets returned by the backend template catalog."));
    }
    if (std::any_of(document.value().graph.edges.begin(), document.value().graph.edges.end(),
                    [&](const auto& edge) {
                        return edge.kind == blueprint::EdgeKind::kExec &&
                               edge.to_node_id == request.target_node_id &&
                               edge.to_pin_id == request.target_pin_id;
                    })) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "target exec socket is already connected",
            "target_pin_id", "Remove the existing exec connection first."));
    }
    if (source->control.kind != blueprint::ControlNodeKind::kSequence &&
        std::any_of(document.value().graph.edges.begin(), document.value().graph.edges.end(),
                    [&](const auto& edge) {
                        return edge.kind == blueprint::EdgeKind::kExec &&
                               edge.from_node_id == request.source_node_id &&
                               edge.from_pin_id == request.source_pin_id;
                    })) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "exec output already has a successor; use Flow.Sequence for ordered fan-out",
            "source_pin_id", "Insert Flow.Sequence or remove the existing connection."));
    }

    blueprint::Edge edge;
    edge.id = unique_edge_id(document.value().graph,
        "exec-" + request.source_node_id + "-to-" + request.target_node_id);
    edge.from_node_id = request.source_node_id;
    edge.from_pin_id = request.source_pin_id;
    edge.to_node_id = request.target_node_id;
    edge.to_pin_id = request.target_pin_id;
    edge.kind = blueprint::EdgeKind::kExec;
    const auto edge_id = edge.id;
    GraphPatch patch;
    patch.expected_revision = document.value().revision;
    GraphPatchOperation operation;
    operation.kind = GraphPatchKind::kAddEdge;
    operation.edge = std::move(edge);
    patch.operations.push_back(std::move(operation));
    const auto status = apply_graph_patch(request.session_id, patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    GraphMutationResult result;
    result.created_edge_id = edge_id;
    auto graph = export_graph_json(request.session_id);
    result.graph_json = graph.ok() ? graph.value() : std::string{};
    for (const auto& session : list_sessions()) {
        if (session.session_id == request.session_id) result.session = session;
    }
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> OpenOceanEngine::connect_compatible_fields(
    const ConnectCompatibleFieldsRequest& request) {
    if (request.session_id.empty() || request.source_node_id.empty() ||
        request.target_node_id.empty() || request.source_node_id == request.target_node_id) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "session_id and two distinct endpoint nodes are required",
            "node_id",
            "Select an upstream node and a distinct downstream node."));
    }
    auto templates = list_blueprint_node_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());
    auto document_text = export_blueprint_document_json(request.session_id);
    if (document_text.is_error()) {
        return Result<GraphMutationResult>::Error(document_text.status());
    }
    auto document = blueprint::BlueprintDocument::from_json(document_text.value());
    if (document.is_error()) return Result<GraphMutationResult>::Error(document.status());
    const auto* source = document.value().graph.find_node(request.source_node_id);
    const auto* target = document.value().graph.find_node(request.target_node_id);
    if (source == nullptr || target == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kPluginNotFound,
            "compatible-field endpoint node does not exist",
            "node_id",
            "Create both nodes before connecting compatible fields."));
    }

    const BlueprintNodeTemplate* source_template = nullptr;
    const BlueprintNodeTemplate* target_template = nullptr;
    for (const auto& templ : templates.value()) {
        if (source_template == nullptr && template_matches_node(templ, *source)) {
            source_template = &templ;
        }
        if (target_template == nullptr && template_matches_node(templ, *target)) {
            target_template = &templ;
        }
    }
    if (source_template == nullptr || target_template == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kPluginNotFound,
            "node template metadata is unavailable",
            "node_template",
            "Install both plugin packages before connecting their fields."));
    }

    std::vector<blueprint::Edge> candidate_edges;
    std::size_t binding_count = 0;
    for (const auto& output : source_template->sockets) {
        if (output.direction != SocketDirection::kOutput || !output.connectable) continue;
        for (const auto& input : target_template->sockets) {
            if (input.direction != SocketDirection::kInput || !input.connectable ||
                input.field_path != output.field_path ||
                !socket_contracts_compatible(output, input) ||
                target_field_already_bound(document.value().graph,
                                           request.target_node_id,
                                           input.pin_id,
                                           input.field_path)) {
                continue;
            }
            auto edge = std::find_if(candidate_edges.begin(), candidate_edges.end(),
                [&](const blueprint::Edge& item) {
                    return item.from_pin_id == output.pin_id && item.to_pin_id == input.pin_id;
                });
            if (edge == candidate_edges.end()) {
                const auto edge_id = unique_edge_id(
                    document.value().graph,
                    "edge-" + request.source_node_id + "-to-" + request.target_node_id +
                        "-" + output.pin_id + "-to-" + input.pin_id + "-compatible");
                candidate_edges.push_back(make_field_binding_edge(
                    edge_id,
                    request.source_node_id,
                    output.pin_id,
                    request.target_node_id,
                    input.pin_id,
                    output.field_path,
                    input.field_path));
            } else {
                contracts::FieldBinding binding;
                binding.target_field = input.field_path;
                binding.source = contracts::BindingSource::upstream_field(
                    request.source_node_id, output.field_path);
                edge->field_bindings.push_back(std::move(binding));
            }
            ++binding_count;
            break;
        }
    }
    if (binding_count == 0U) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kTypeMismatch,
            "no unconnected same-name fields have compatible contracts",
            "field_bindings",
            "Connect one field manually or insert an explicit adapter plugin."));
    }

    GraphPatch patch;
    patch.expected_revision = document.value().revision;
    const auto first_edge_id = candidate_edges.front().id;
    for (auto& edge : candidate_edges) {
        GraphPatchOperation operation;
        operation.kind = GraphPatchKind::kAddEdge;
        operation.edge = std::move(edge);
        patch.operations.push_back(std::move(operation));
    }
    auto status = apply_graph_patch(request.session_id, patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    GraphMutationResult result;
    result.created_edge_id = first_edge_id;
    result.affected_binding_count = binding_count;
    auto graph = export_graph_json(request.session_id);
    result.graph_json = graph.ok() ? graph.value() : std::string{};
    for (const auto& session : list_sessions()) {
        if (session.session_id == request.session_id) result.session = session;
    }
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> OpenOceanEngine::update_node_field_value(
    const UpdateNodeFieldValueRequest& request) {
    if (request.field_path.empty() || request.field_path.find('\0') != std::string::npos) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "field_path must be a non-empty safe dotted path",
            "field_path", "Use a field path declared by the plugin schema."));
    }
    auto templates = list_blueprint_node_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());
    auto document_text = export_blueprint_document_json(request.session_id);
    if (document_text.is_error()) return Result<GraphMutationResult>::Error(document_text.status());
    auto document = blueprint::BlueprintDocument::from_json(document_text.value());
    if (document.is_error()) return Result<GraphMutationResult>::Error(document.status());
    const auto* node = document.value().graph.find_node(request.node_id);
    if (node == nullptr || find_socket(templates.value(), *node, request.pin_id,
                                      request.field_path, SocketDirection::kInput) == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "input field is not declared by the node template",
            "field_path", "Use an editable input socket from the template catalog."));
    }
    Json value = Json::parse(request.value_json, nullptr, false);
    if (value.is_discarded()) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kJsonSyntax, "field value is not valid JSON", "value",
            "Send the editor value as valid JSON."));
    }
    Json payload = Json::object();
    const auto existing = document.value().node_payloads.find(request.node_id);
    if (existing != document.value().node_payloads.end()) payload = existing->second;
    Json* cursor = &payload;
    std::size_t begin = 0;
    while (true) {
        const auto end = request.field_path.find('.', begin);
        const auto part = request.field_path.substr(begin, end - begin);
        if (part.empty()) {
            return Result<GraphMutationResult>::Error(app_status(
                ErrorCode::kInvalidArgument, "field_path contains an empty segment",
                "field_path", "Use dot-separated object field names."));
        }
        if (end == std::string::npos) {
            (*cursor)[part] = std::move(value);
            break;
        }
        auto& next = (*cursor)[part];
        if (next.is_null()) next = Json::object();
        if (!next.is_object()) {
            return Result<GraphMutationResult>::Error(app_status(
                ErrorCode::kTypeMismatch, "field_path traverses a non-object value",
                "field_path", "Replace the parent value with an object or use a valid leaf path."));
        }
        cursor = &next;
        begin = end + 1;
    }
    GraphPatch patch;
    patch.expected_revision = document.value().revision;
    GraphPatchOperation operation;
    operation.kind = GraphPatchKind::kSetNodePayloadJson;
    operation.node_id = request.node_id;
    operation.payload_json = payload.dump();
    patch.operations.push_back(std::move(operation));
    auto status = apply_graph_patch(request.session_id, patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    GraphMutationResult result;
    auto graph = export_graph_json(request.session_id);
    result.graph_json = graph.ok() ? graph.value() : std::string{};
    for (const auto& session : list_sessions()) if (session.session_id == request.session_id) result.session = session;
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> OpenOceanEngine::remove_blueprint_connection(
    const std::string& session_id, const std::string& edge_id) {
    auto document_text = export_blueprint_document_json(session_id);
    if (document_text.is_error()) return Result<GraphMutationResult>::Error(document_text.status());
    auto document = blueprint::BlueprintDocument::from_json(document_text.value());
    if (document.is_error()) return Result<GraphMutationResult>::Error(document.status());
    if (document.value().graph.find_edge(edge_id) == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument, "connection edge does not exist", "edge_id",
            "Refresh the graph before removing a connection."));
    }
    GraphPatch patch;
    patch.expected_revision = document.value().revision;
    GraphPatchOperation operation;
    operation.kind = GraphPatchKind::kRemoveEdge;
    operation.edge_id = edge_id;
    patch.operations.push_back(std::move(operation));
    auto status = apply_graph_patch(session_id, patch);
    if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    GraphMutationResult result;
    auto graph = export_graph_json(session_id);
    result.graph_json = graph.ok() ? graph.value() : std::string{};
    for (const auto& session : list_sessions()) if (session.session_id == session_id) result.session = session;
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> OpenOceanEngine::create_value_control_for_socket(
    const CreateValueControlRequest& request) {
    if (request.session_id.empty()) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kFieldMissing,
            "socket-control requires session_id",
            "session_id",
            "Create a session before mutating graph sockets."));
    }
    if (request.target_node_id.empty() || request.target_pin_id.empty() ||
        request.target_field.empty()) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kFieldMissing,
            "socket-control requires target node, pin, and field",
            "target",
            "Provide target_node_id, target_pin_id, and target_field."));
    }

    auto templates = impl_->list_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());

    std::unique_lock<std::mutex> lock(impl_->mutex);
    auto session_it = impl_->sessions.find(request.session_id);
    if (session_it == impl_->sessions.end()) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "session does not exist: " + request.session_id,
            "session_id",
            "Create a session before creating socket controls."));
    }
    if (running(session_it->second.summary.lifecycle) ||
        session_it->second.summary.lifecycle == SessionLifecycle::kPaused) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "cannot create socket control while session has active work",
            "session.lifecycle",
            "Cancel or finish the active run before editing sockets."));
    }

    auto* target_node = session_it->second.document.graph.find_node(request.target_node_id);
    if (target_node == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kPluginNotFound,
            "target node does not exist: " + request.target_node_id,
            "target_node_id",
            "Create or load the target plugin node first."));
    }
    auto* target_pin = target_node->find_pin(request.target_pin_id);
    if (target_pin == nullptr || target_pin->direction != blueprint::PinDirection::kInput) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "target pin is not an input pin",
            "target_pin_id",
            "Connect value controls to plugin input field sockets."));
    }
    const auto* socket = find_socket(templates.value(),
                                     *target_node,
                                     request.target_pin_id,
                                     request.target_field,
                                     SocketDirection::kInput);
    if (socket == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "target field socket is not declared by the node template",
            "target_field",
            "Use a field path exported by the plugin editor schema."));
    }
    if (target_field_already_bound(session_it->second.document.graph,
                                   request.target_node_id,
                                   request.target_pin_id,
                                   request.target_field)) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "target field socket is already connected",
            "target_field",
            "Remove the existing edge before connecting another value source."));
    }

    auto kind = request.control_kind == SocketValueKind::kAuto
        ? infer_value_kind(*socket)
        : request.control_kind;
    if (!value_kind_compatible(kind, *socket)) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kTypeMismatch,
            "requested control kind is incompatible with target socket",
            "control_kind",
            "Let the backend infer the control kind or choose a compatible control."));
    }
    auto value = default_value_for_kind(kind, *socket, request.value_json);
    auto value_status = validate_control_value(kind, value, *socket);
    if (!value_status.ok()) return Result<GraphMutationResult>::Error(value_status);

    const auto control_id = unique_node_id(session_it->second.document.graph,
        "control-" + request.target_node_id + "-" + request.target_field);
    const auto edge_id = unique_edge_id(session_it->second.document.graph,
        "edge-" + control_id + "-to-" + request.target_node_id);
    const auto manifest_node_id = manifest_node_for_value_kind(kind);
    auto control = make_value_control_node(control_id,
                                           manifest_node_id,
                                           std::string(socket->display_name.empty()
                                               ? socket->field_path
                                               : socket->display_name) + " Control",
                                           target_node->metadata.position_x - 260.0,
                                           target_node->metadata.position_y + 24.0);
    auto edge = make_field_binding_edge(edge_id,
                                        control.id,
                                        "value",
                                        request.target_node_id,
                                        request.target_pin_id,
                                        "value",
                                        request.target_field);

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
    set_payload.payload_json = payload.dump();
    patch.operations.push_back(std::move(set_payload));
    GraphPatchOperation add_edge;
    add_edge.kind = GraphPatchKind::kAddEdge;
    add_edge.edge = std::move(edge);
    patch.operations.push_back(std::move(add_edge));

    if (session_it->second.project_binding.has_value()) {
        patch.expected_revision = session_it->second.document.revision;
        lock.unlock();
        auto status = apply_graph_patch(request.session_id, patch);
        if (!status.ok()) return Result<GraphMutationResult>::Error(status);
        lock.lock();
        session_it = impl_->sessions.find(request.session_id);
        if (session_it == impl_->sessions.end()) return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument, "session closed during socket mutation",
                       "session_id", "Retry against an active session."));
    } else {
        auto status = impl_->apply_patch_locked(session_it->second, patch);
        if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    }

    GraphMutationResult result;
    result.session = impl_->make_summary(session_it->second);
    result.created_node_id = control_id;
    result.created_edge_id = edge_id;
    result.graph_json = session_it->second.document.graph.to_json();
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<GraphMutationResult> OpenOceanEngine::create_sink_for_socket(
    const CreateSocketSinkRequest& request) {
    if (request.session_id.empty()) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kFieldMissing,
            "socket-sink requires session_id",
            "session_id",
            "Create a session before mutating graph sockets."));
    }
    if (request.source_node_id.empty() || request.source_pin_id.empty() ||
        request.source_field.empty()) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kFieldMissing,
            "socket-sink requires source node, pin, and field",
            "source",
            "Provide source_node_id, source_pin_id, and source_field."));
    }
    if (!request.path.empty() && unsafe_relative_path(request.path)) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "socket sink path must be a safe relative artifact path",
            "path",
            "Use a relative file name under the run artifact directory."));
    }

    auto templates = impl_->list_templates();
    if (templates.is_error()) return Result<GraphMutationResult>::Error(templates.status());

    std::unique_lock<std::mutex> lock(impl_->mutex);
    auto session_it = impl_->sessions.find(request.session_id);
    if (session_it == impl_->sessions.end()) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "session does not exist: " + request.session_id,
            "session_id",
            "Create a session before creating socket sinks."));
    }
    if (running(session_it->second.summary.lifecycle) ||
        session_it->second.summary.lifecycle == SessionLifecycle::kPaused) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "cannot create socket sink while session has active work",
            "session.lifecycle",
            "Cancel or finish the active run before editing sockets."));
    }

    auto* source_node = session_it->second.document.graph.find_node(request.source_node_id);
    if (source_node == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kPluginNotFound,
            "source node does not exist: " + request.source_node_id,
            "source_node_id",
            "Create or load the source plugin node first."));
    }
    auto* source_pin = source_node->find_pin(request.source_pin_id);
    if (source_pin == nullptr || source_pin->direction != blueprint::PinDirection::kOutput) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "source pin is not an output pin",
            "source_pin_id",
            "Connect sinks to plugin output field sockets."));
    }
    const auto* socket = find_socket(templates.value(),
                                     *source_node,
                                     request.source_pin_id,
                                     request.source_field,
                                     SocketDirection::kOutput);
    if (socket == nullptr) {
        return Result<GraphMutationResult>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "source field socket is not declared by the node template",
            "source_field",
            "Use a field path exported by the plugin editor schema."));
    }
    auto sink_status = validate_sink_kind(request.sink_kind, *socket);
    if (!sink_status.ok()) return Result<GraphMutationResult>::Error(sink_status);

    const auto sink_id = unique_node_id(session_it->second.document.graph,
        "sink-" + request.source_node_id + "-" + request.source_field);
    const auto edge_id = unique_edge_id(session_it->second.document.graph,
        "edge-" + request.source_node_id + "-to-" + sink_id);
    auto sink = make_sink_node(sink_id,
                               request.sink_kind,
                               source_node->metadata.position_x + 420.0,
                               source_node->metadata.position_y + 24.0);
    const auto target_pin = input_pin_for_sink_kind(request.sink_kind);
    auto edge = make_field_binding_edge(edge_id,
                                        request.source_node_id,
                                        request.source_pin_id,
                                        sink.id,
                                        target_pin,
                                        request.source_field,
                                        "value");

    Json payload = Json::object();
    payload["path"] = request.path.empty()
        ? default_sink_path(*socket, request.sink_kind)
        : request.path.generic_string();

    GraphPatch patch;
    GraphPatchOperation add_node;
    add_node.kind = GraphPatchKind::kAddNode;
    add_node.node = std::move(sink);
    patch.operations.push_back(std::move(add_node));
    GraphPatchOperation set_payload;
    set_payload.kind = GraphPatchKind::kSetNodePayloadJson;
    set_payload.node_id = sink_id;
    set_payload.payload_json = payload.dump();
    patch.operations.push_back(std::move(set_payload));
    GraphPatchOperation add_edge;
    add_edge.kind = GraphPatchKind::kAddEdge;
    add_edge.edge = std::move(edge);
    patch.operations.push_back(std::move(add_edge));

    if (session_it->second.project_binding.has_value()) {
        patch.expected_revision = session_it->second.document.revision;
        lock.unlock();
        auto status = apply_graph_patch(request.session_id, patch);
        if (!status.ok()) return Result<GraphMutationResult>::Error(status);
        lock.lock();
        session_it = impl_->sessions.find(request.session_id);
        if (session_it == impl_->sessions.end()) return Result<GraphMutationResult>::Error(
            app_status(ErrorCode::kInvalidArgument, "session closed during socket mutation",
                       "session_id", "Retry against an active session."));
    } else {
        auto status = impl_->apply_patch_locked(session_it->second, patch);
        if (!status.ok()) return Result<GraphMutationResult>::Error(status);
    }

    GraphMutationResult result;
    result.session = impl_->make_summary(session_it->second);
    result.created_node_id = sink_id;
    result.created_edge_id = edge_id;
    result.graph_json = session_it->second.document.graph.to_json();
    return Result<GraphMutationResult>::Ok(std::move(result));
}

Result<plugin::InstalledPluginPackage> OpenOceanEngine::install_plugin(
    const fs::path& apkg_root,
    plugin::PluginInstallMode mode) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->active_runs != 0U) {
        return Result<plugin::InstalledPluginPackage>::Error(app_status(
            ErrorCode::kRuntimeError,
            "plugin installation is blocked while runs are active",
            "engine.active_runs",
            "Wait for active runs to complete or cancel them before changing the plugin store."));
    }
    plugin::PluginInstallOptions options;
    options.plugin_store_root = impl_->config.plugin_store_root;
    options.mode = mode;
    return plugin::install_apkg_package(apkg_root, options);
}

Result<plugin::RemovedPluginPackage> OpenOceanEngine::uninstall_plugin(
    const std::string& plugin_id,
    const std::string& plugin_version) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->active_runs != 0U) {
        return Result<plugin::RemovedPluginPackage>::Error(app_status(
            ErrorCode::kRuntimeError,
            "plugin removal is blocked while runs are active",
            "engine.active_runs",
            "Wait for active runs to complete or cancel them before changing the plugin store."));
    }
    plugin::PluginInstallOptions options;
    options.plugin_store_root = impl_->config.plugin_store_root;
    return plugin::uninstall_apkg_package(plugin_id, plugin_version, options);
}

Result<std::vector<plugin::PluginStoreEntry>> OpenOceanEngine::list_plugins() const {
    return plugin::list_installed_plugins(impl_->config.plugin_store_root);
}

Result<plugin::ApkgPackage> OpenOceanEngine::inspect_plugin(const fs::path& apkg_root) const {
    return plugin::inspect_apkg_package(apkg_root);
}

Result<CompositePackageInspection> OpenOceanEngine::inspect_composite_package(
    const std::string& plugin_id,
    const std::string& plugin_version) const {
    return detail::CompositePackageService(impl_->config).inspect(
        plugin_id, plugin_version);
}

Result<CompositeDependencyGraph> OpenOceanEngine::resolve_package_dependency_graph(
    const std::string& plugin_id,
    const std::string& plugin_version) const {
    return detail::CompositePackageService(impl_->config).dependency_graph(
        plugin_id, plugin_version);
}

Result<CompositeDerivationResult> OpenOceanEngine::derive_composite_to_project(
    DeriveCompositeRequest request) {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->active_runs != 0U) {
            return Result<CompositeDerivationResult>::Error(app_status(
                ErrorCode::kRuntimeError,
                "composite derivation is blocked while runs are active",
                "engine.active_runs", "Wait for active runs to finish."));
        }
        const auto found = impl_->projects.find(request.project_id);
        if (found == impl_->projects.end()) {
            return Result<CompositeDerivationResult>::Error(app_status(
                ErrorCode::kInvalidArgument, "project is not open", "project_id",
                "Open the target project before deriving a package."));
        }
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    auto result = detail::CompositePackageService(impl_->config).derive(
        handle->workspace, std::move(request));
    if (result.ok()) {
        impl_->maybe_autosave_locked(*handle, result.value().transaction.affected_assets);
    }
    return result;
}

Result<CompositeBuildResult> OpenOceanEngine::build_composite_package(
    BuildCompositeRequest request) {
    std::shared_ptr<Impl::ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->active_runs != 0U) {
            return Result<CompositeBuildResult>::Error(app_status(
                ErrorCode::kRuntimeError,
                "composite build is blocked while runs are active",
                "engine.active_runs", "Wait for active runs to finish."));
        }
        const auto found = impl_->projects.find(request.project_id);
        if (found == impl_->projects.end()) {
            return Result<CompositeBuildResult>::Error(app_status(
                ErrorCode::kInvalidArgument, "project is not open", "project_id",
                "Open the derived project before building."));
        }
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return detail::CompositePackageService(impl_->config).build(
        handle->workspace, std::move(request));
}

plugin::ApkgValidationReport OpenOceanEngine::validate_composite_package(
    const fs::path& package_path,
    plugin::ApkgValidationProfile profile) const {
    return detail::CompositePackageService(impl_->config).validate(
        package_path, profile);
}
Result<plugin::ResolvedPluginRuntime> OpenOceanEngine::resolve_plugin_runtime(
    const std::string& plugin_id,
    const std::string& plugin_version) {
    artifact::SharedArtifactBudget budget;
    budget.max_total_bytes = impl_->config.shared_artifact_budget_bytes;
    budget.max_run_bytes = impl_->config.shared_artifact_budget_bytes;
    budget.max_node_bytes = impl_->config.shared_artifact_budget_bytes;
    auto store = std::make_shared<artifact::SharedArtifactStore>(budget, 1, impl_->artifact_budget);

    plugin::RuntimeResolveOptions options;
    options.plugin_store_root = impl_->config.plugin_store_root;
    options.plugin_id = plugin_id;
    options.plugin_version = plugin_version;
    options.process_root = impl_->config.process_pool_root / ".resolve";
    options.shared_artifacts = store.get();
    if (!impl_->config.export_root.empty()) {
        options.environment["OPENOCEAN_EXPORT_ROOT"] = impl_->config.export_root.string();
    }
    auto resolved = plugin::resolve_process_worker_runtime(options);
    if (resolved.is_error()) return resolved;

    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->resolver_artifact_stores.push_back(std::move(store));
    return resolved;
}

Result<InstalledSample> OpenOceanEngine::load_installed_sample(
    const std::string& plugin_id,
    const std::string& plugin_version) const {
    auto graph = plugin::load_installed_sample_graph(impl_->config.plugin_store_root,
                                                     plugin_id,
                                                     plugin_version);
    if (graph.is_error()) {
        return Result<InstalledSample>::Error(graph.status());
    }
    auto payload = plugin::load_installed_sample_payload(impl_->config.plugin_store_root,
                                                        plugin_id,
                                                        plugin_version);
    if (payload.is_error()) {
        return Result<InstalledSample>::Error(payload.status());
    }

    InstalledSample sample;
    sample.plugin_id = plugin_id;
    sample.plugin_version = plugin_version;
    sample.graph_json = graph.value().to_json();
    sample.payload_json = std::string(payload.value().begin(), payload.value().end());
    auto document = blueprint::BlueprintDocument::from_graph(graph.value());
    if (document.is_error()) return Result<InstalledSample>::Error(document.status());
    auto payload_json = Json::parse(sample.payload_json, nullptr, false);
    if (payload_json.is_discarded()) {
        return Result<InstalledSample>::Error(app_status(
            ErrorCode::kJsonSyntax,
            "installed sample payload is not valid JSON",
            "sample.payload_json",
            "Rebuild the package with a valid sample payload."));
    }
    document.value().node_payloads[sample.sample_node_id] = payload_json;
    auto digest_status = document.value().refresh_content_digest();
    if (!digest_status.ok()) return Result<InstalledSample>::Error(std::move(digest_status));
    sample.blueprint_document_json = document.value().to_json();
    return Result<InstalledSample>::Ok(std::move(sample));
}

Result<RunHandle> OpenOceanEngine::start_run(const std::string& session_id,
                                             RunOptions options) {
    blueprint::BlueprintDocument document;
    std::shared_ptr<Impl::RunRecord> run;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        auto begin = impl_->begin_run_locked(session_id, options, document);
        if (begin.is_error()) return Result<RunHandle>::Error(begin.status());
        run = std::move(begin).value();
    }

    const auto run_id = options.run_id;
    run->worker = std::thread([this,
                               session_id,
                               run,
                               document = std::move(document),
                               options = std::move(options)]() mutable {
        (void)impl_->execute_run(session_id, run, std::move(document),
                                 options);
    });
    return Result<RunHandle>::Ok(RunHandle{session_id, run_id});
}

Result<RunHandle> OpenOceanEngine::start_debug_run(
    const std::string& session_id, debug::DebugSessionConfig config,
    RunOptions options) {
    if (options.run_id.empty()) options.run_id = make_run_id(session_id);
    if (config.debug_session_id.empty()) config.debug_session_id = "debug." + options.run_id;
    config.run_id = options.run_id;
    options.debug_config = std::move(config);
    return start_run(session_id, std::move(options));
}

Result<EngineRunStatus> OpenOceanEngine::run_blocking(const std::string& session_id,
                                                      RunOptions options) {
    blueprint::BlueprintDocument document;
    std::shared_ptr<Impl::RunRecord> run;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        auto begin = impl_->begin_run_locked(session_id, options, document);
        if (begin.is_error()) return Result<EngineRunStatus>::Error(begin.status());
        run = std::move(begin).value();
    }
    auto status = impl_->execute_run(session_id, run, std::move(document),
                                     options);
    return Result<EngineRunStatus>::Ok(std::move(status));
}

Result<RunHandle> OpenOceanEngine::resume_run(const std::string& session_id,
                                              RunOptions options) {
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto it = impl_->sessions.find(session_id);
        if (it == impl_->sessions.end()) {
            return Result<RunHandle>::Error(app_status(
                ErrorCode::kInvalidArgument,
                "session does not exist: " + session_id,
                "session_id",
                "Create a session before resuming."));
        }
        if (it->second.summary.lifecycle != SessionLifecycle::kPaused) {
            return Result<RunHandle>::Error(app_status(
                ErrorCode::kInvalidArgument,
                "resume requires a paused session",
                "session.lifecycle",
                "Resume only from a paused RunSnapshot."));
        }
        if (options.resume_snapshot_path.empty()) {
            options.resume_snapshot_path = it->second.summary.last_snapshot_path;
        }
    }
    return start_run(session_id, std::move(options));
}

Status OpenOceanEngine::request_pause(const std::string& run_id, std::string reason) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->runs.find(run_id);
    if (it == impl_->runs.end() || !it->second->control) {
        return app_status(ErrorCode::kInvalidArgument,
                          "run does not exist: " + run_id,
                          "run_id",
                          "Pause only an active run created by the engine.");
    }
    if (!running(it->second->status.lifecycle)) return Status::Ok();
    it->second->control->request_pause(std::move(reason));
    it->second->status.lifecycle = SessionLifecycle::kPausing;
    return Status::Ok();
}

Status OpenOceanEngine::request_cancel(const std::string& run_id) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->runs.find(run_id);
    if (it == impl_->runs.end() || !it->second->control) {
        return app_status(ErrorCode::kInvalidArgument,
                          "run does not exist: " + run_id,
                          "run_id",
                          "Cancel only an active run created by the engine.");
    }
    auto& run = *it->second;
    if (run.status.lifecycle == SessionLifecycle::kPaused) {
        provenance::ProvenanceWriter writer;
        auto snapshot = writer.read_json(run.status.snapshot_path);
        if (!snapshot.ok()) return snapshot.status();
        snapshot.value().metadata.outcome = provenance::RunOutcome::kCancelled;
        snapshot.value().attributes["checkpoint.abandoned"] = "true";
        auto saved = writer.write_json(snapshot.value(), run.status.snapshot_path);
        if (!saved.ok()) return saved;
        run.control->request_cancel();
        run.status.lifecycle = SessionLifecycle::kCancelled;
        run.status.status = api::RunnerStatus::kRuntimeFailed;
        run.status.execution.cancelled += std::max(std::size_t{1}, run.status.execution.paused);
        run.status.execution.paused = 0;
        run.status.execution.all_succeeded = false;
        runtime::ExecutionEvent event;
        event.type = runtime::ExecutionEvent::Type::kRunCancelled;
        event.run_id = run_id;
        event.message = "Paused checkpoint cancelled";
        impl_->append_event_locked(it->second, event);
        const auto session = impl_->sessions.find(run.status.session_id);
        if (session != impl_->sessions.end() && session->second.summary.lifecycle == SessionLifecycle::kPaused &&
            session->second.summary.last_snapshot_path == run.status.snapshot_path)
            session->second.summary.lifecycle = SessionLifecycle::kCancelled;
        return Status::Ok();
    }
    if (!running(run.status.lifecycle)) return Status::Ok();
    it->second->control->request_cancel();
    if (it->second->debug_controller) (void)it->second->debug_controller->cancel();
    if (it->second->simulation_control) it->second->simulation_control->close();
    // Cancellation is a request. The execution path publishes the terminal state
    // after observing it and completing run-owned cleanup.
    return Status::Ok();
}

Result<debug::DebugSessionStatus> OpenOceanEngine::debug_status(
    const std::string& id) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    for (const auto& [_, run] : impl_->runs) if (run->debug_controller &&
        run->debug_controller->status().debug_session_id == id)
        return Result<debug::DebugSessionStatus>::Ok(run->debug_controller->status());
    return Result<debug::DebugSessionStatus>::Error(
        ErrorCode::kInvalidArgument, "debug session does not exist");
}

Status OpenOceanEngine::set_debug_breakpoints(
    const std::string& id, std::vector<debug::DebugBreakpoint> values) {
    std::shared_ptr<debug::DebugController> controller;
    { std::lock_guard<std::mutex> lock(impl_->mutex); for (const auto& [_, run] : impl_->runs)
        if (run->debug_controller && run->debug_controller->status().debug_session_id == id)
            { controller=run->debug_controller;break; } }
    return controller ? controller->set_breakpoints(std::move(values))
                      : app_status(ErrorCode::kInvalidArgument,"debug session does not exist",
                                   "debug_session_id","Use an active debug session id.");
}

Status OpenOceanEngine::set_debug_watches(
    const std::string& id, std::vector<debug::DebugWatch> values) {
    std::shared_ptr<debug::DebugController> controller;
    { std::lock_guard<std::mutex> lock(impl_->mutex); for (const auto& [_, run] : impl_->runs)
        if (run->debug_controller && run->debug_controller->status().debug_session_id == id)
            { controller=run->debug_controller;break; } }
    return controller ? controller->set_watches(std::move(values))
                      : app_status(ErrorCode::kInvalidArgument,"debug session does not exist",
                                   "debug_session_id","Use an active debug session id.");
}

#define OO_DEBUG_COMMAND(method_name, controller_method) \
Status OpenOceanEngine::method_name(const std::string& id) { \
    std::shared_ptr<debug::DebugController> controller; \
    { std::lock_guard<std::mutex> lock(impl_->mutex); for (const auto& [_, run] : impl_->runs) \
        if (run->debug_controller && run->debug_controller->status().debug_session_id == id) \
            { controller=run->debug_controller;break; } } \
    return controller ? controller->controller_method() \
        : app_status(ErrorCode::kInvalidArgument,"debug session does not exist", \
                     "debug_session_id","Use an active debug session id."); \
}
OO_DEBUG_COMMAND(debug_continue, continue_execution)
OO_DEBUG_COMMAND(debug_step_into, step_into)
OO_DEBUG_COMMAND(debug_step_over, step_over)
OO_DEBUG_COMMAND(debug_step_event, step_event)
OO_DEBUG_COMMAND(close_debug_session, cancel)
#undef OO_DEBUG_COMMAND

Result<std::vector<debug::DebugCallFrame>> OpenOceanEngine::debug_call_stack(
    const std::string& id) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    for (const auto& [_, run] : impl_->runs) if (run->debug_controller &&
        run->debug_controller->status().debug_session_id == id)
        return Result<std::vector<debug::DebugCallFrame>>::Ok(run->debug_controller->call_stack());
    return Result<std::vector<debug::DebugCallFrame>>::Error(
        ErrorCode::kInvalidArgument,"debug session does not exist");
}

Result<std::vector<debug::DebugWatchValue>> OpenOceanEngine::debug_watch_values(
    const std::string& id) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    for (const auto& [_, run] : impl_->runs) if (run->debug_controller &&
        run->debug_controller->status().debug_session_id == id)
        return Result<std::vector<debug::DebugWatchValue>>::Ok(run->debug_controller->watch_values());
    return Result<std::vector<debug::DebugWatchValue>>::Error(
        ErrorCode::kInvalidArgument,"debug session does not exist");
}

Status OpenOceanEngine::submit_external_event(
    const std::string& run_id, simulation::SimulationEvent event) {
    std::shared_ptr<simulation::SimulationEventControl> control;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto it = impl_->runs.find(run_id);
        if (it == impl_->runs.end() || !it->second->simulation_control ||
            !running(it->second->status.lifecycle)) {
            return app_status(ErrorCode::kInvalidArgument,
                              "run does not accept external simulation events: " + run_id,
                              "run_id",
                              "Submit events only while a simulation run is active.");
        }
        control = it->second->simulation_control;
    }
    return control->submit(std::move(event));
}

Status OpenOceanEngine::close_external_event_input(const std::string& run_id) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto it = impl_->runs.find(run_id);
    if (it == impl_->runs.end() || !it->second->simulation_control) {
        return app_status(ErrorCode::kInvalidArgument,
                          "run does not have simulation input: " + run_id,
                          "run_id", "Close input only for a run created by the engine.");
    }
    it->second->simulation_control->close();
    return Status::Ok();
}

Result<simulation::SimulationStatus> OpenOceanEngine::simulation_status(
    const std::string& run_id) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto it = impl_->runs.find(run_id);
    const auto* status = it == impl_->runs.end() ? nullptr : &it->second->status.simulation;
    if (status == nullptr || !status->has_value()) {
        return Result<simulation::SimulationStatus>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "simulation status is not available for run: " + run_id,
            "run_id", "Query a simulation run after its first status is available."));
    }
    return Result<simulation::SimulationStatus>::Ok(**status);
}

Result<EngineRunStatus> OpenOceanEngine::run_status(const std::string& run_id) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto it = impl_->runs.find(run_id);
    if (it == impl_->runs.end()) {
        return Result<EngineRunStatus>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "run does not exist: " + run_id,
            "run_id",
            "Query only a run created by the engine."));
    }
    return Result<EngineRunStatus>::Ok(it->second->status);
}

EngineResourceStatus OpenOceanEngine::resource_status() const {
    std::unique_lock<std::mutex> lock(impl_->mutex);
    impl_->sample_resources_locked("engine.status");
    const auto summary = impl_->resource_ledger.summary();
    EngineResourceStatus status;
    static_cast<resource::ResourceLedgerSummary&>(status) = summary;
    status.quiescence_status = summary.current.observation.quiescent()
        ? Status::Ok()
        : Status::Error(ErrorCode::kResourceExhausted,
                        "Engine resources are not quiescent");
    return status;
}

Result<EngineEvents> OpenOceanEngine::events_since(const std::string& run_id,
                                                   std::uint64_t sequence) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto it = impl_->runs.find(run_id);
    if (it == impl_->runs.end()) {
        return Result<EngineEvents>::Error(app_status(
            ErrorCode::kInvalidArgument,
            "run does not exist: " + run_id,
            "run_id",
            "Read events only for a run created by the engine."));
    }
    EngineEvents out;
    out.dropped_count = it->second->dropped_events;
    out.next_sequence = it->second->next_sequence;
    for (const auto& event : it->second->events) {
        if (event.sequence > sequence) out.events.push_back(event);
    }
    return Result<EngineEvents>::Ok(std::move(out));
}

Result<trace::TraceSummary> OpenOceanEngine::trace_summary(
    const std::string& run_id) const {
    fs::path path;
    std::optional<trace::TraceSummary> recorded;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto it = impl_->runs.find(run_id);
        if (it == impl_->runs.end()) {
            return Result<trace::TraceSummary>::Error(app_status(
                ErrorCode::kInvalidArgument,
                "run does not exist: " + run_id,
                "run_id",
                "Query Trace only for a run created by the engine."));
        }
        const auto lifecycle = it->second->status.lifecycle;
        if (lifecycle != SessionLifecycle::kCompleted &&
            lifecycle != SessionLifecycle::kFailed &&
            lifecycle != SessionLifecycle::kCancelled) {
            return Result<trace::TraceSummary>::Error(app_status(
                ErrorCode::kInvalidArgument,
                "Trace artifact is not finalized for run: " + run_id,
                "run_id",
                "Use events_since while the run is active, then query Trace at a terminal state."));
        }
        path = it->second->status.trace_path;
        recorded = it->second->status.trace_summary;
    }
    if (path.empty() || !recorded.has_value()) {
        return Result<trace::TraceSummary>::Error(app_status(
            ErrorCode::kFileNotFound,
            "run did not produce a Trace artifact: " + run_id,
            "run_id",
            "Start the run with write_trace enabled."));
    }
    auto artifact = trace::read_trace_artifact(path);
    if (!artifact.ok()) return Result<trace::TraceSummary>::Error(artifact.status());
    if (artifact.value().summary.payload_digest != recorded->payload_digest) {
        return Result<trace::TraceSummary>::Error(app_status(
            ErrorCode::kCacheCorrupt,
            "Trace artifact digest does not match the run record",
            "run_id",
            "Treat the Trace as damaged and preserve the RunSnapshot for audit."));
    }
    return Result<trace::TraceSummary>::Ok(std::move(artifact).value().summary);
}

Result<trace::TraceEventPage> OpenOceanEngine::trace_events(
    const std::string& run_id,
    const trace::TraceEventQuery& query) const {
    auto summary = trace_summary(run_id);
    if (!summary.ok()) return Result<trace::TraceEventPage>::Error(summary.status());
    auto artifact = trace::read_trace_artifact(summary.value().output_path);
    if (!artifact.ok()) return Result<trace::TraceEventPage>::Error(artifact.status());
    return trace::query_trace_artifact(artifact.value(), query);
}

Status OpenOceanEngine::build_report(const fs::path& snapshot_path,
                                     const fs::path& report_path) const {
    return write_report_from_snapshot(snapshot_path, report_path);
}

}  // namespace openocean::app
