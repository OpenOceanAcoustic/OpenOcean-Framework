#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "openocean/app/control_contract.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/base/status.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/contracts/field_binding.hpp"
#include "openocean/diagnostics/severity.hpp"
#include "openocean/version.hpp"

namespace {

using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;

constexpr std::uintmax_t kMaxScenarioBytes = 32ULL * 1024ULL * 1024ULL;

struct ProbeOptions {
    fs::path workspace_root;
    fs::path plugin_store_root;
};

struct ScenarioOptions {
    fs::path scenario_path;
    fs::path workspace_root;
    fs::path plugin_store_root;
    fs::path output_path;
};

struct InteractiveOptions {
    fs::path workspace_root;
    fs::path plugin_store_root;
};

void print_usage(std::ostream& out) {
    out << "Usage:\n"
        << "  openocean_app_host --help\n"
        << "  openocean_app_host contract --json\n"
        << "  openocean_app_host probe --workspace <dir> --plugin-store <dir>\n"
        << "  openocean_app_host scenario <scenario.json> --workspace <dir> "
           "[--plugin-store <dir>] --out <result.json>\n"
        << "  openocean_app_host interactive --workspace <dir> --plugin-store <dir>\n";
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

[[nodiscard]] Json runner_result_json(const openocean::api::RunnerResult& result) {
    Json diagnostics = Json::array();
    for (const auto& diagnostic : result.diagnostics) {
        diagnostics.push_back(diagnostic_json(diagnostic));
    }
    Json out;
    out["ok"] = result.ok();
    out["stage"] = std::string(openocean::api::to_string(result.stage));
    out["status"] = std::string(openocean::api::to_string(result.status));
    out["diagnostics"] = std::move(diagnostics);
    if (result.plan.has_value()) {
        out["plan"] = Json{
            {"id", result.plan->id},
            {"graph_id", result.plan->graph_id},
            {"node_count", result.plan->nodes.size()},
        };
    }
    return out;
}

[[nodiscard]] Json run_status_json(const openocean::app::EngineRunStatus& status) {
    Json diagnostics = Json::array();
    for (const auto& diagnostic : status.diagnostics) {
        diagnostics.push_back(diagnostic_json(diagnostic));
    }
    Json result{
        {"ok", status.ok()},
        {"session_id", status.session_id},
        {"run_id", status.run_id},
        {"lifecycle", std::string(openocean::app::to_string(status.lifecycle))},
        {"stage", std::string(openocean::api::to_string(status.stage))},
        {"status", std::string(openocean::api::to_string(status.status))},
        {"snapshot_path", status.snapshot_path.string()},
        {"report_path", status.report_path.string()},
        {"trace_path", status.trace_path.string()},
        {"trace_event_count",
         status.trace_summary.has_value() ? status.trace_summary->event_count : 0U},
        {"trace_dropped_telemetry_events",
         status.trace_summary.has_value() ? status.trace_summary->dropped_telemetry_events : 0U},
        {"trace_payload_digest",
         status.trace_summary.has_value() ? status.trace_summary->payload_digest : std::string{}},
        {"event_count", status.event_count},
        {"dropped_event_count", status.dropped_event_count},
        {"execution",
         Json{
             {"all_succeeded", status.execution.all_succeeded},
             {"completed_with_recovery", status.execution.completed_with_recovery},
             {"handled_failures", status.execution.handled_failures},
             {"succeeded", status.execution.succeeded},
             {"failed", status.execution.failed},
             {"cancelled", status.execution.cancelled},
             {"paused", status.execution.paused},
             {"skipped_by_cache", status.execution.skipped_by_cache},
             {"skipped_by_resume", status.execution.skipped_by_resume},
             {"skipped_by_control", status.execution.skipped_by_control},
         }},
        {"diagnostics", std::move(diagnostics)},
    };
    if (status.simulation.has_value()) {
        result["simulation"] =
            Json{{"processed_events", status.simulation->processed_events},
                 {"emitted_events", status.simulation->emitted_events},
                 {"pending_events", status.simulation->pending_events},
                 {"checkpoint_path", status.simulation->checkpoint_path.string()},
                 {"external_event_log_path", status.simulation->external_event_log_path.string()},
                 {"external_event_log_digest", status.simulation->external_event_log_digest}};
        result["simulation"]["current_time_ns"] = status.simulation->current_time_ns.has_value()
                                                      ? Json(*status.simulation->current_time_ns)
                                                      : Json(nullptr);
    }
    return result;
}

[[nodiscard]] Json resource_observation_json(
    const openocean::resource::ResourceObservation& value) {
    return Json{
        {"active_runs", value.active_runs},
        {"queued_thread_tasks", value.queued_thread_tasks},
        {"active_thread_tasks", value.active_thread_tasks},
        {"active_process_workers", value.active_process_workers},
        {"idle_process_workers", value.idle_process_workers},
        {"active_worker_leases", value.active_worker_leases},
        {"shared_allocations", value.shared_allocations},
        {"shared_bytes", value.shared_bytes},
        {"managed_temp_directories", value.managed_temp_directories},
    };
}

[[nodiscard]] Json resource_status_json(const openocean::app::EngineResourceStatus& status) {
    return Json{
        {"quiescent", status.quiescence_status.ok()},
        {"status", status_json(status.quiescence_status)},
        {"current", resource_observation_json(status.current.observation)},
        {"peak", resource_observation_json(status.peak)},
        {"sample_count", status.samples.size()},
        {"dropped_samples", status.dropped_samples},
    };
}

[[nodiscard]] Json run_handle_json(const openocean::app::RunHandle& handle) {
    return Json{
        {"session_id", handle.session_id},
        {"run_id", handle.run_id},
    };
}

[[nodiscard]] Json event_json(const openocean::app::EngineEvent& event) {
    return Json{
        {"sequence", event.sequence},
        {"run_id", event.run_id},
        {"node_id", event.node_id},
        {"type", event.type},
        {"message", event.message},
        {"outcome_id", event.outcome_id},
        {"outcome_class", event.outcome_class},
        {"route_kind", event.route_kind},
        {"target_node_id", event.target_node_id},
        {"target_pin_id", event.target_pin_id},
        {"failure_handled", event.failure_handled},
    };
}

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

[[nodiscard]] openocean::app::EngineConfig engine_config(const fs::path& workspace_root,
                                                         const fs::path& plugin_store_root) {
    std::error_code ec;
    auto normalized_workspace = fs::weakly_canonical(workspace_root, ec);
    if (ec) normalized_workspace = fs::absolute(workspace_root).lexically_normal();
    openocean::app::EngineConfig config;
    config.workspace_root = normalized_workspace;
    config.plugin_store_root =
        plugin_store_root.empty() ? normalized_workspace / "plugin_store" : plugin_store_root;
    config.cache_root = normalized_workspace / "cache";
    config.snapshot_root = normalized_workspace / "snapshots";
    config.report_root = normalized_workspace / "reports";
    config.process_pool_root = normalized_workspace / "process_pool";
    config.export_root = normalized_workspace / "exports";
    config.max_concurrent_runs = 4;
    config.event_ring_capacity = 4096;
    return config;
}

[[nodiscard]] fs::path resolve_path(const fs::path& workspace_root, const Json& object,
                                    std::string_view key) {
    if (!object.contains(key) || !object.at(key).is_string()) return {};
    fs::path path = object.at(key).get<std::string>();
    if (path.is_relative()) path = workspace_root / path;
    return path;
}

[[nodiscard]] openocean::Result<std::string> read_text_limited(const fs::path& path,
                                                               std::string field_path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || ec) {
        return openocean::Result<std::string>::Error(host_status(
            openocean::ErrorCode::kFileNotFound, "file does not exist: " + path.string(),
            std::move(field_path), "Pass an existing regular file."));
    }
    const auto size = fs::file_size(path, ec);
    if (ec || size > kMaxScenarioBytes) {
        return openocean::Result<std::string>::Error(host_status(
            openocean::ErrorCode::kResourceExhausted, "file is too large: " + path.string(),
            std::move(field_path), "Keep host JSON files within the supported size limit."));
    }
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return openocean::Result<std::string>::Error(
            host_status(openocean::ErrorCode::kIoError, "failed to open file: " + path.string(),
                        std::move(field_path), "Check file permissions."));
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return openocean::Result<std::string>::Ok(buffer.str());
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

[[nodiscard]] openocean::Status write_text(const fs::path& path, const std::string& text) {
    auto status = ensure_output_parent(path);
    if (!status.ok()) return status;
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        return host_status(openocean::ErrorCode::kIoError,
                           "failed to open output file: " + path.string(), "out",
                           "Choose a writable output path.");
    }
    file << text;
    return openocean::Status::Ok();
}

[[nodiscard]] std::string json_text_value(const Json& object, std::string_view key) {
    if (!object.contains(key)) return {};
    const auto& value = object.at(key);
    if (value.is_string()) return value.get<std::string>();
    return value.dump();
}

[[nodiscard]] openocean::app::RunOptions run_options_from_command(const fs::path& workspace_root,
                                                                  const Json& command) {
    openocean::app::RunOptions options;
    options.run_id = command.value("run_id", std::string{});
    options.workflow_name = command.value("workflow_name", std::string{});
    options.snapshot_path = resolve_path(workspace_root, command, "snapshot");
    options.report_path = resolve_path(workspace_root, command, "report");
    options.trace_path = resolve_path(workspace_root, command, "trace");
    options.cache_root = resolve_path(workspace_root, command, "cache_root");
    options.resume_snapshot_path = resolve_path(workspace_root, command, "resume_snapshot");
    options.write_report = command.value("write_report", !options.report_path.empty());
    options.write_trace = command.value("write_trace", !options.trace_path.empty());
    if (command.contains("simulation") && command.at("simulation").is_object()) {
        const auto& value = command.at("simulation");
        options.simulation_options = openocean::simulation::SimulationRunOptions{};
        const auto mode = value.value("external_event_mode", std::string{"disabled"});
        if (mode == "record") {
            options.simulation_options->external_event_mode =
                openocean::simulation::ExternalEventMode::kRecord;
        } else if (mode == "replay") {
            options.simulation_options->external_event_mode =
                openocean::simulation::ExternalEventMode::kReplay;
        } else if (mode == "live_record") {
            options.simulation_options->external_event_mode =
                openocean::simulation::ExternalEventMode::kLiveRecord;
        }
        options.simulation_options->external_event_log_path =
            resolve_path(workspace_root, value, "external_event_log");
        options.simulation_options->checkpoint_path =
            resolve_path(workspace_root, value, "checkpoint");
        options.simulation_options->resume_checkpoint_path =
            resolve_path(workspace_root, value, "resume_checkpoint");
    }
    return options;
}

[[nodiscard]] Json trace_summary_json(const openocean::trace::TraceSummary& summary) {
    return Json{{"format_version", summary.format_version},
                {"event_count", summary.event_count},
                {"critical_event_count", summary.critical_event_count},
                {"telemetry_event_count", summary.telemetry_event_count},
                {"dropped_telemetry_events", summary.dropped_telemetry_events},
                {"filtered_events", summary.filtered_events},
                {"rejected_critical_events", summary.rejected_critical_events},
                {"file_size_bytes", summary.file_size_bytes},
                {"payload_digest", summary.payload_digest}};
}

[[nodiscard]] Json trace_event_json(const openocean::trace::TraceEvent& event) {
    return Json{{"sequence", event.sequence},
                {"monotonic_ns", event.monotonic_ns},
                {"thread_id", event.thread_id},
                {"channel", std::string(openocean::trace::to_string(event.channel))},
                {"importance", std::string(openocean::trace::to_string(event.importance))},
                {"name", event.name},
                {"run_id", event.run_id},
                {"node_id", event.node_id},
                {"span_id", event.span_id},
                {"parent_span_id", event.parent_span_id},
                {"attributes", event.attributes}};
}

[[nodiscard]] std::optional<openocean::trace::TraceChannel> trace_channel(std::string_view value) {
    using openocean::trace::TraceChannel;
    if (value == "runtime") return TraceChannel::kRuntime;
    if (value == "node") return TraceChannel::kNode;
    if (value == "cache") return TraceChannel::kCache;
    if (value == "process") return TraceChannel::kProcess;
    if (value == "artifact") return TraceChannel::kArtifact;
    if (value == "scheduler") return TraceChannel::kScheduler;
    if (value == "control") return TraceChannel::kControl;
    if (value == "diagnostic") return TraceChannel::kDiagnostic;
    if (value == "debug") return TraceChannel::kDebug;
    return std::nullopt;
}

[[nodiscard]] openocean::debug::DebugBreakpoint parse_debug_breakpoint(const Json& value) {
    openocean::debug::DebugBreakpoint out;
    out.breakpoint_id = value.value("breakpoint_id", std::string{});
    const auto kind = value.value("kind", std::string{"before_node"});
    out.kind = kind == "after_node" ? openocean::debug::DebugBreakpointKind::kAfterNode
               : kind == "event"    ? openocean::debug::DebugBreakpointKind::kEvent
                                    : openocean::debug::DebugBreakpointKind::kBeforeNode;
    out.asset_id = value.value("asset_id", std::string{});
    out.call_site_path = value.value("call_site_path", std::string{});
    out.node_id = value.value("node_id", std::string{});
    out.interface_asset_id = value.value("interface_asset_id", std::string{});
    out.method_id = value.value("method_id", std::string{});
    return out;
}

[[nodiscard]] openocean::debug::DebugWatch parse_debug_watch(const Json& value) {
    openocean::debug::DebugWatch out;
    out.watch_id = value.value("watch_id", std::string{});
    const auto kind = value.value("kind", std::string{"node_input"});
    if (kind == "node_output")
        out.kind = openocean::debug::DebugWatchKind::kNodeOutput;
    else if (kind == "callable_parameter")
        out.kind = openocean::debug::DebugWatchKind::kCallableParameter;
    else if (kind == "callable_return")
        out.kind = openocean::debug::DebugWatchKind::kCallableReturn;
    else if (kind == "state_cell")
        out.kind = openocean::debug::DebugWatchKind::kStateCell;
    else if (kind == "event_payload")
        out.kind = openocean::debug::DebugWatchKind::kEventPayload;
    out.asset_id = value.value("asset_id", std::string{});
    out.call_site_path = value.value("call_site_path", std::string{});
    out.node_id = value.value("node_id", std::string{});
    out.pin_id = value.value("pin_id", std::string{});
    out.field_path = value.value("field_path", std::string{});
    out.state_id = value.value("state_id", std::string{});
    out.interface_asset_id = value.value("interface_asset_id", std::string{});
    out.method_id = value.value("method_id", std::string{});
    return out;
}

[[nodiscard]] openocean::debug::DebugSessionConfig parse_debug_config(const Json& command) {
    openocean::debug::DebugSessionConfig config;
    config.debug_session_id = command.value("debug_session_id", std::string{});
    config.pause_timeout = std::chrono::milliseconds(command.value("pause_timeout_ms", 1800000LL));
    for (const auto& value : command.value("breakpoints", Json::array()))
        config.breakpoints.push_back(parse_debug_breakpoint(value));
    for (const auto& value : command.value("watches", Json::array()))
        config.watches.push_back(parse_debug_watch(value));
    return config;
}

[[nodiscard]] Json debug_status_json(const openocean::debug::DebugSessionStatus& value) {
    return Json{{"debug_session_id", value.debug_session_id},
                {"run_id", value.run_id},
                {"state", std::string(openocean::debug::to_string(value.state))},
                {"pause_reason", std::string(openocean::debug::to_string(value.pause_reason))},
                {"step_mode", std::string(openocean::debug::to_string(value.step_mode))},
                {"breakpoint_id", value.breakpoint_id},
                {"breakpoint_hit_count", value.breakpoint_hit_count},
                {"command_sequence", value.command_sequence},
                {"node_id", value.boundary.node_id},
                {"boundary", std::string(openocean::debug::to_string(value.boundary.kind))},
                {"message", value.message}};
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
            op.payload_json = json_text_value(item, "payload_json");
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
                        openocean::contracts::FieldBinding::from_json(binding_json.dump());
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

bool parse_probe_args(int argc, const char* const* argv, ProbeOptions& options,
                      std::string& error) {
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--workspace") {
            if (i + 1 >= argc) {
                error = "--workspace requires a value";
                return false;
            }
            options.workspace_root = argv[++i];
        } else if (arg == "--plugin-store") {
            if (i + 1 >= argc) {
                error = "--plugin-store requires a value";
                return false;
            }
            options.plugin_store_root = argv[++i];
        } else {
            error = "unknown argument: " + arg;
            return false;
        }
    }
    if (options.workspace_root.empty() || options.plugin_store_root.empty()) {
        error = "probe requires --workspace and --plugin-store";
        return false;
    }
    return true;
}

bool parse_scenario_args(int argc, const char* const* argv, ScenarioOptions& options,
                         std::string& error) {
    if (argc < 3) {
        error = "scenario requires <scenario.json>";
        return false;
    }
    options.scenario_path = argv[2];
    for (int i = 3; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--workspace") {
            if (i + 1 >= argc) {
                error = "--workspace requires a value";
                return false;
            }
            options.workspace_root = argv[++i];
        } else if (arg == "--plugin-store") {
            if (i + 1 >= argc) {
                error = "--plugin-store requires a value";
                return false;
            }
            options.plugin_store_root = argv[++i];
        } else if (arg == "--out") {
            if (i + 1 >= argc) {
                error = "--out requires a value";
                return false;
            }
            options.output_path = argv[++i];
        } else {
            error = "unknown argument: " + arg;
            return false;
        }
    }
    if (options.workspace_root.empty() || options.output_path.empty()) {
        error = "scenario requires --workspace and --out";
        return false;
    }
    return true;
}

bool parse_interactive_args(int argc, const char* const* argv, InteractiveOptions& options,
                            std::string& error) {
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--workspace") {
            if (i + 1 >= argc) {
                error = "--workspace requires a value";
                return false;
            }
            options.workspace_root = argv[++i];
        } else if (arg == "--plugin-store") {
            if (i + 1 >= argc) {
                error = "--plugin-store requires a value";
                return false;
            }
            options.plugin_store_root = argv[++i];
        } else {
            error = "unknown argument: " + arg;
            return false;
        }
    }
    if (options.workspace_root.empty() || options.plugin_store_root.empty()) {
        error = "interactive requires --workspace and --plugin-store";
        return false;
    }
    return true;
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

[[nodiscard]] Json socket_json(const openocean::app::BlueprintSocketDescriptor& socket) {
    return Json{
        {"socket_id", socket.socket_id},
        {"node_template_id", socket.node_template_id},
        {"pin_id", socket.pin_id},
        {"field_path", socket.field_path},
        {"direction", std::string(openocean::app::to_string(socket.direction))},
        {"schema_id", socket.schema_id},
        {"type_id", socket.type_id},
        {"value_type", socket.value_type},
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
    return Json{
        {"session", session_json(result.session)},
        {"created_node_id", result.created_node_id},
        {"updated_node_id", result.updated_node_id},
        {"created_edge_id", result.created_edge_id},
        {"affected_binding_count", result.affected_binding_count},
        {"graph_json", result.graph_json},
    };
}

int probe(const ProbeOptions& options) {
    openocean::app::OpenOceanEngine engine(
        engine_config(options.workspace_root, options.plugin_store_root));

    Json out;
    out["ok"] = true;
    out["host"] = "openocean_app_host";
    out["version"] = openocean::library_version().to_string();
    out["workspace_root"] = options.workspace_root.string();
    out["plugin_store_root"] = options.plugin_store_root.string();
    out["sessions"] = Json::array();
    for (const auto& session : engine.list_sessions()) {
        out["sessions"].push_back(session_json(session));
    }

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
        out["ok"] = false;
        out["status"] = status_json(plugins.status());
        std::cout << out.dump() << "\n";
        return 2;
    }

    std::cout << out.dump() << "\n";
    return 0;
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

[[nodiscard]] Json interactive_success(std::string id, std::string command,
                                       Json result = Json::object()) {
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
    return Json{{"public_pin_id", binding.public_pin_id},
                {"direction", std::string(openocean::plugin::to_string(binding.direction))},
                {"kind", std::string(openocean::plugin::to_string(binding.kind))},
                {"schema_id", binding.schema_id},
                {"type_id", binding.type_id},
                {"internal_asset_id", binding.internal_asset_id},
                {"internal_node_id", binding.internal_node_id},
                {"internal_pin_id", binding.internal_pin_id},
                {"field_path", binding.field_path}};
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
    for (const auto& [id, document] : inspection.asset_documents) {
        documents[id] = Json::parse(document);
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
parse_composite_bindings(const Json& command) {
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
        binding.field_path = value.value("field_path", std::string{});
        bindings.push_back(std::move(binding));
    }
    return openocean::Result<decltype(bindings)>::Ok(std::move(bindings));
}

[[nodiscard]] openocean::Result<openocean::project::BlueprintTransaction>
parse_blueprint_transaction(const Json& command) {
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
            auto asset = openocean::project::BlueprintAsset::from_json(
                item["asset"].is_string() ? item["asset"].get<std::string>()
                                          : item["asset"].dump());
            if (asset.is_error())
                return openocean::Result<openocean::project::BlueprintTransaction>::Error(
                    asset.status());
            asset_command.asset = std::move(asset).value();
        } else if (kind == "apply_graph_patch") {
            asset_command.kind = openocean::project::AssetCommandKind::kApplyGraphPatch;
            auto patch = parse_graph_patch(item);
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

[[nodiscard]] std::optional<Json> execute_command(openocean::app::OpenOceanEngine& engine,
                                                  const fs::path& workspace_root,
                                                  const Json& command) {
    if (!command.is_object()) {
        return command_failure("", host_status(openocean::ErrorCode::kTypeMismatch,
                                               "scenario command must be an object", "commands[]",
                                               "Use object commands."));
    }
    const auto name = command.value("command", std::string{});
    if (name.empty()) {
        return command_failure(name, command_field_missing("command", "command"));
    }

    if (name == "probe") {
        auto out = command_success(name);
        out["host"] = "openocean_app_host";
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

    if (name == "list_control_commands") {
        auto out = command_success(name);
        out["contract_version"] = std::string(openocean::app::kApplicationControlContractVersion);
        out["commands"] = Json::array();
        for (const auto& descriptor : openocean::app::application_control_commands()) {
            out["commands"].push_back(control_command_json(descriptor));
        }
        out["command_count"] = openocean::app::application_control_commands().size();
        return out;
    }

    if (name == "create_session") {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto created = engine.create_session(session_id);
        if (created.is_error()) return command_failure(name, created.status());
        auto out = command_success(name);
        out["session"] = session_json(created.value());
        return out;
    }

    if (name == "list_sessions") {
        auto out = command_success(name);
        out["sessions"] = Json::array();
        for (const auto& session : engine.list_sessions()) {
            out["sessions"].push_back(session_json(session));
        }
        return out;
    }

    if (name == "create_project" || name == "open_project") {
        const auto project_root = resolve_path(workspace_root, command, "project_root");
        if (project_root.empty())
            return command_failure(name, command_field_missing(name, "project_root"));
        openocean::Result<openocean::app::ProjectSummary> result = [&] {
            if (name == "create_project") {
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

    if (name == "close_project") {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        auto status = engine.close_project(project_id);
        return status.ok() ? std::optional<Json>(command_success(name))
                           : std::optional<Json>(command_failure(name, status));
    }

    if (name == "project_status") {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        auto status = engine.project_status(project_id);
        if (status.is_error()) return command_failure(name, status.status());
        auto out = command_success(name);
        out["project"] = project_summary_json(status.value());
        return out;
    }

    if (name == "inspect_composite_package" || name == "resolve_package_dependency_graph") {
        const auto plugin_id = command.value("plugin_id", std::string{});
        const auto plugin_version = command.value("plugin_version", std::string{});
        if (plugin_id.empty()) {
            return command_failure(name, command_field_missing(name, "plugin_id"));
        }
        if (name == "inspect_composite_package") {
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

    if (name == "derive_composite_to_project") {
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

    if (name == "build_composite_package") {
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

    if (name == "validate_composite_package") {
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

    if (name == "list_blueprint_assets") {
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

    if (name == "get_blueprint_asset") {
        const auto project_id = command.value("project_id", std::string{});
        auto asset_id =
            openocean::project::AssetId::parse(command.value("asset_id", std::string{}));
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        if (!asset_id.ok()) return command_failure(name, asset_id.status());
        auto asset = engine.get_blueprint_asset(project_id, asset_id.value());
        if (!asset.ok()) return command_failure(name, asset.status());
        auto out = command_success(name);
        out["asset"] = Json::parse(asset.value().to_json());
        return out;
    }

    if (name == "create_blueprint_asset") {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        openocean::project::BlueprintAsset asset;
        if (command.contains("asset")) {
            auto parsed = openocean::project::BlueprintAsset::from_json(
                command.at("asset").is_string() ? command.at("asset").get<std::string>()
                                                : command.at("asset").dump());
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
            expected_sequence = command.at("expected_sequence").get<std::uint64_t>();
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

    if (name == "rename_blueprint_asset" || name == "delete_blueprint_asset" ||
        name == "restore_blueprint_asset" || name == "update_blueprint_language_contract") {
        const auto project_id = command.value("project_id", std::string{});
        auto asset_id =
            openocean::project::AssetId::parse(command.value("asset_id", std::string{}));
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        if (!asset_id.ok()) return command_failure(name, asset_id.status());
        const auto author = command.value("author", std::string{"app_host"});
        std::optional<std::uint64_t> expected_revision;
        if (command.contains("expected_revision")) {
            expected_revision = command.at("expected_revision").get<std::uint64_t>();
        }
        openocean::Result<openocean::project::TransactionResult> result = [&] {
            if (name == "rename_blueprint_asset") {
                return engine.rename_blueprint_asset(
                    project_id, asset_id.value(), command.value("display_name", std::string{}),
                    command.value("relative_path", std::string{}), author, expected_revision);
            }
            if (name == "delete_blueprint_asset") {
                return engine.delete_blueprint_asset(project_id, asset_id.value(), author,
                                                     expected_revision);
            }
            if (name == "restore_blueprint_asset") {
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

    if (name == "undo_project_transaction" || name == "redo_project_transaction") {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        const auto author = command.value("author", std::string{"app_host"});
        auto result = name == "undo_project_transaction"
                          ? engine.undo_project_transaction(project_id, author)
                          : engine.redo_project_transaction(project_id, author);
        if (result.is_error()) return command_failure(name, result.status());
        auto out = command_success(name);
        out["transaction"] = transaction_result_json(result.value());
        return out;
    }

    if (name == "project_history") {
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

    if (name == "save_project_checkpoint") {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        auto status = engine.save_project_checkpoint(project_id);
        return status.ok() ? std::optional<Json>(command_success(name))
                           : std::optional<Json>(command_failure(name, status));
    }

    if (name == "autosave_blueprint_asset") {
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

    if (name == "project_recovery_candidates") {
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

    if (name == "recover_blueprint_asset" || name == "discard_project_recovery_candidate") {
        const auto project_id = command.value("project_id", std::string{});
        auto candidate_id =
            openocean::project::AssetId::parse(command.value("candidate_id", std::string{}));
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        if (candidate_id.is_error()) return command_failure(name, candidate_id.status());
        if (name == "discard_project_recovery_candidate") {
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

    if (name == "empty_project_trash") {
        const auto project_id = command.value("project_id", std::string{});
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        auto result = engine.empty_project_trash(project_id);
        if (result.is_error()) return command_failure(name, result.status());
        auto out = command_success(name);
        out["purged_count"] = result.value();
        return out;
    }

    if (name == "diff_blueprint_assets") {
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

    if (name == "install_plugin") {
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

    if (name == "uninstall_plugin") {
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

    if (name == "run_blocking") {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto options = run_options_from_command(workspace_root, command);
        auto result = engine.run_blocking(session_id, std::move(options));
        if (result.is_error()) return command_failure(name, result.status());
        auto out = command_success(name);
        out["result"] = run_status_json(result.value());
        out["run_ok"] = result.value().ok();
        return out;
    }

    if (name == "start_run") {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto options = run_options_from_command(workspace_root, command);
        auto handle = engine.start_run(session_id, std::move(options));
        if (handle.is_error()) return command_failure(name, handle.status());
        auto out = command_success(name);
        out["handle"] = run_handle_json(handle.value());
        return out;
    }

    if (name == "resume_run") {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto options = run_options_from_command(workspace_root, command);
        auto handle = engine.resume_run(session_id, std::move(options));
        if (handle.is_error()) return command_failure(name, handle.status());
        auto out = command_success(name);
        out["handle"] = run_handle_json(handle.value());
        return out;
    }

    if (name == "request_pause") {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        auto status = engine.request_pause(run_id, command.value("reason", std::string{}));
        if (!status.ok()) return command_failure(name, status);
        auto out = command_success(name);
        out["run_id"] = run_id;
        return out;
    }

    if (name == "request_cancel") {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        auto status = engine.request_cancel(run_id);
        if (!status.ok()) return command_failure(name, status);
        auto out = command_success(name);
        out["run_id"] = run_id;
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

    if (name == "start_debug_run") {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto handle = engine.start_debug_run(session_id, parse_debug_config(command),
                                             run_options_from_command(workspace_root, command));
        if (!handle.ok()) return command_failure(name, handle.status());
        auto out = command_success(name);
        out["handle"] = run_handle_json(handle.value());
        out["debug_session_id"] =
            command.value("debug_session_id", std::string{"debug." + handle.value().run_id});
        return out;
    }

    if (name == "debug_status" || name == "set_debug_breakpoints" || name == "set_debug_watches" ||
        name == "debug_continue" || name == "debug_step_into" || name == "debug_step_over" ||
        name == "debug_step_event" || name == "debug_call_stack" || name == "debug_watch_values" ||
        name == "close_debug_session") {
        const auto id = command.value("debug_session_id", std::string{});
        if (id.empty())
            return command_failure(name, command_field_missing(name, "debug_session_id"));
        auto out = command_success(name);
        if (name == "debug_status") {
            auto value = engine.debug_status(id);
            if (!value.ok()) return command_failure(name, value.status());
            out["debug"] = debug_status_json(value.value());
        } else if (name == "set_debug_breakpoints") {
            std::vector<openocean::debug::DebugBreakpoint> values;
            for (const auto& value : command.value("breakpoints", Json::array()))
                values.push_back(parse_debug_breakpoint(value));
            auto status = engine.set_debug_breakpoints(id, std::move(values));
            if (!status.ok()) return command_failure(name, status);
        } else if (name == "set_debug_watches") {
            std::vector<openocean::debug::DebugWatch> values;
            for (const auto& value : command.value("watches", Json::array()))
                values.push_back(parse_debug_watch(value));
            auto status = engine.set_debug_watches(id, std::move(values));
            if (!status.ok()) return command_failure(name, status);
        } else if (name == "debug_call_stack") {
            auto stack = engine.debug_call_stack(id);
            if (!stack.ok()) return command_failure(name, stack.status());
            out["frames"] = Json::array();
            for (const auto& frame : stack.value())
                out["frames"].push_back(Json{{"frame_id", frame.frame_id},
                                             {"asset_id", frame.asset_id},
                                             {"asset_digest", frame.asset_digest},
                                             {"call_site_path", frame.call_site_path},
                                             {"current_node_id", frame.current_node_id}});
        } else if (name == "debug_watch_values") {
            auto values = engine.debug_watch_values(id);
            if (!values.ok()) return command_failure(name, values.status());
            out["values"] = Json::array();
            for (const auto& value : values.value())
                out["values"].push_back(Json{{"watch_id", value.watch_id},
                                             {"schema_id", value.schema_id},
                                             {"type_id", value.type_id},
                                             {"preview", value.preview},
                                             {"digest", value.digest},
                                             {"bytes", value.bytes},
                                             {"truncated", value.truncated},
                                             {"pending", value.pending},
                                             {"attributes", value.attributes}});
        } else {
            openocean::Status status = openocean::Status::Ok();
            if (name == "debug_continue")
                status = engine.debug_continue(id);
            else if (name == "debug_step_into")
                status = engine.debug_step_into(id);
            else if (name == "debug_step_over")
                status = engine.debug_step_over(id);
            else if (name == "debug_step_event")
                status = engine.debug_step_event(id);
            else
                status = engine.close_debug_session(id);
            if (!status.ok()) return command_failure(name, status);
        }
        out["debug_session_id"] = id;
        return out;
    }

    if (name == "validate_blueprint_asset" || name == "run_blueprint_asset" ||
        name == "inspect_function_signature" || name == "list_interface_bindings") {
        const auto project_id = command.value("project_id", std::string{});
        auto asset_id =
            openocean::project::AssetId::parse(command.value("asset_id", std::string{}));
        if (project_id.empty())
            return command_failure(name, command_field_missing(name, "project_id"));
        if (!asset_id.ok()) return command_failure(name, asset_id.status());
        auto out = command_success(name);
        if (name == "validate_blueprint_asset") {
            auto result = engine.validate_blueprint_asset(project_id, asset_id.value());
            out["result"] = runner_result_json(result);
            out["validation_ok"] = result.ok();
        } else if (name == "run_blueprint_asset") {
            auto result = engine.run_blueprint_asset(
                project_id, asset_id.value(), run_options_from_command(workspace_root, command));
            if (!result.ok()) return command_failure(name, result.status());
            out["result"] = run_status_json(result.value());
            out["run_ok"] = result.value().ok();
        } else if (name == "inspect_function_signature") {
            auto signature = engine.inspect_function_signature(project_id, asset_id.value());
            if (!signature.ok()) return command_failure(name, signature.status());
            nlohmann::json serialized = signature.value();
            out["signature"] = Json::parse(serialized.dump());
        } else {
            auto bindings = engine.list_interface_bindings(project_id, asset_id.value());
            if (!bindings.ok()) return command_failure(name, bindings.status());
            nlohmann::json serialized = bindings.value();
            out["bindings"] = Json::parse(serialized.dump());
        }
        return out;
    }

    if (name == "language_program_status") {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        auto status = engine.language_program_status(run_id);
        if (!status.ok()) return command_failure(name, status.status());
        auto out = command_success(name);
        out["run_id"] = status.value().run_id;
        out["root_asset_id"] = status.value().root_asset_id;
        out["program_digest"] = status.value().program_digest;
        out["callable_count"] = status.value().callable_count;
        out["interface_binding_count"] = status.value().interface_binding_count;
        return out;
    }

    if (name == "submit_external_event") {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        openocean::simulation::SimulationEvent event;
        event.event_id = command.value("event_id", std::string{});
        event.target_node_id = command.value("target_node_id", std::string{});
        event.target_pin_id = command.value("target_pin_id", std::string{});
        const auto time = openocean::simulation::SimTime::from_nanoseconds(
            command.value("time_ns", std::int64_t{0}));
        if (!time.ok()) return command_failure(name, time.status());
        event.time = time.value();
        event.priority = command.value("priority", std::int32_t{0});
        const auto payload = command.value("payload", Json::object()).dump();
        event.payload.assign(payload.begin(), payload.end());
        auto status = engine.submit_external_event(run_id, std::move(event));
        if (!status.ok()) return command_failure(name, status);
        auto out = command_success(name);
        out["run_id"] = run_id;
        return out;
    }

    if (name == "close_external_event_input") {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        auto status = engine.close_external_event_input(run_id);
        if (!status.ok()) return command_failure(name, status);
        auto out = command_success(name);
        out["run_id"] = run_id;
        return out;
    }

    if (name == "simulation_status") {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        auto status = engine.simulation_status(run_id);
        if (!status.ok()) return command_failure(name, status.status());
        auto out = command_success(name);
        out["processed_events"] = status.value().processed_events;
        out["emitted_events"] = status.value().emitted_events;
        out["pending_events"] = status.value().pending_events;
        const auto& time = status.value().current_time_ns;
        out["current_time_ns"] = time.has_value() ? Json(*time) : Json(nullptr);
        return out;
    }

    if (name == "build_report") {
        const auto snapshot = resolve_path(workspace_root, command, "snapshot");
        const auto report = resolve_path(workspace_root, command, "report");
        auto status = engine.build_report(snapshot, report);
        if (!status.ok()) return command_failure(name, status);
        auto out = command_success(name);
        out["snapshot_path"] = snapshot.string();
        out["report_path"] = report.string();
        return out;
    }

    if (name == "events_since") {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        const auto sequence = command.value("sequence", std::uint64_t{0});
        auto events = engine.events_since(run_id, sequence);
        if (events.is_error()) return command_failure(name, events.status());
        auto out = command_success(name);
        out["event_count"] = events.value().events.size();
        out["dropped_count"] = events.value().dropped_count;
        out["next_sequence"] = events.value().next_sequence;
        out["events"] = Json::array();
        for (const auto& event : events.value().events) {
            out["events"].push_back(event_json(event));
        }
        return out;
    }

    if (name == "trace_summary" || name == "trace_events") {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        if (name == "trace_summary") {
            auto summary = engine.trace_summary(run_id);
            if (!summary.ok()) return command_failure(name, summary.status());
            auto out = command_success(name);
            out["summary"] = trace_summary_json(summary.value());
            return out;
        }
        openocean::trace::TraceEventQuery query;
        query.after_sequence = command.value("after_sequence", std::uint64_t{0});
        query.limit = command.value("limit", std::size_t{500});
        query.node_id = command.value("node_id", std::string{});
        query.event_name = command.value("event_name", std::string{});
        if (command.contains("channels")) {
            if (!command.at("channels").is_array()) {
                return command_failure(name,
                                       host_status(openocean::ErrorCode::kTypeMismatch,
                                                   "trace channels must be an array", "channels",
                                                   "Use runtime, node, cache, process, artifact, "
                                                   "scheduler, control, diagnostic, or debug."));
            }
            for (const auto& item : command.at("channels")) {
                if (!item.is_string()) {
                    return command_failure(name,
                                           host_status(openocean::ErrorCode::kTypeMismatch,
                                                       "trace channel must be a string", "channels",
                                                       "Use stable channel names."));
                }
                const auto parsed = trace_channel(item.get<std::string>());
                if (!parsed.has_value()) {
                    return command_failure(
                        name,
                        host_status(openocean::ErrorCode::kInvalidArgument,
                                    "unknown trace channel: " + item.get<std::string>(), "channels",
                                    "Use a channel declared by the Trace contract."));
                }
                query.channels.push_back(*parsed);
            }
        }
        auto page = engine.trace_events(run_id, query);
        if (!page.ok()) return command_failure(name, page.status());
        auto out = command_success(name);
        out["summary"] = trace_summary_json(page.value().summary);
        out["events"] = Json::array();
        for (const auto& event : page.value().events) {
            out["events"].push_back(trace_event_json(event));
        }
        out["next_sequence"] = page.value().next_sequence;
        out["exhausted"] = page.value().exhausted;
        return out;
    }

    if (name == "run_status") {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        auto status = engine.run_status(run_id);
        if (status.is_error()) return command_failure(name, status.status());
        auto out = command_success(name);
        out["result"] = run_status_json(status.value());
        out["run_ok"] = status.value().ok();
        return out;
    }

    if (name == "resource_status") {
        auto out = command_success(name);
        const auto status = engine.resource_status();
        const auto resources = resource_status_json(status);
        for (const auto& [key, value] : resources.items()) out[key] = value;
        return out;
    }

    if (name == "close_session") {
        const auto session_id = command.value("session_id", std::string{});
        if (session_id.empty())
            return command_failure(name, command_field_missing(name, "session_id"));
        auto status = engine.close_session(session_id);
        if (!status.ok()) return command_failure(name, status);
        return command_success(name);
    }

    return command_failure(
        name,
        host_status(openocean::ErrorCode::kInvalidArgument, "unknown scenario command: " + name,
                    "commands[].command", "Use a supported headless host command."));
}

int run_scenario(const ScenarioOptions& options) {
    auto text = read_text_limited(options.scenario_path, "scenario");
    if (text.is_error()) {
        std::cout << Json{{"ok", false}, {"status", status_json(text.status())}}.dump() << "\n";
        return 2;
    }

    auto scenario = Json::parse(text.value(), nullptr, false);
    if (!scenario.is_object() || !scenario.contains("commands") ||
        !scenario.at("commands").is_array()) {
        auto status = host_status(openocean::ErrorCode::kJsonSyntax,
                                  "scenario JSON must contain commands array", "commands",
                                  "Use {\"commands\":[...]}.");
        std::cout << Json{{"ok", false}, {"status", status_json(status)}}.dump() << "\n";
        return 2;
    }

    auto output_parent = ensure_output_parent(options.output_path);
    if (!output_parent.ok()) {
        std::cout << Json{{"ok", false}, {"status", status_json(output_parent)}}.dump() << "\n";
        return 2;
    }

    openocean::app::OpenOceanEngine engine(
        engine_config(options.workspace_root, options.plugin_store_root));
    Json result;
    result["ok"] = true;
    result["host"] = "openocean_app_host";
    result["workspace_root"] = options.workspace_root.string();
    result["plugin_store_root"] =
        (options.plugin_store_root.empty() ? options.workspace_root / "plugin_store"
                                           : options.plugin_store_root)
            .string();
    result["commands"] = Json::array();

    std::size_t index = 0;
    for (const auto& command : scenario.at("commands")) {
        auto command_result = execute_command(engine, options.workspace_root, command);
        if (!command_result.has_value()) continue;
        (*command_result)["index"] = index;
        const auto command_ok = command_result->value("ok", false);
        result["commands"].push_back(*command_result);
        if (!command_ok) {
            result["ok"] = false;
            result["failed_index"] = index;
            break;
        }
        ++index;
    }

    auto write_status = write_text(options.output_path, result.dump(2));
    if (!write_status.ok()) {
        std::cout << Json{{"ok", false}, {"status", status_json(write_status)}}.dump() << "\n";
        return 2;
    }
    std::cout << Json{
        {"ok", result.value("ok", false)},
        {"output_path", options.output_path.string()},
    }.dump() << "\n";
    return result.value("ok", false) ? 0 : 2;
}

int run_interactive(const InteractiveOptions& options) {
    openocean::app::OpenOceanEngine engine(
        engine_config(options.workspace_root, options.plugin_store_root));

    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        Json response;
        if (line.size() > kMaxScenarioBytes) {
            response = interactive_failure(
                "", "",
                host_status(openocean::ErrorCode::kResourceExhausted,
                            "interactive request line is too large", "stdin",
                            "Keep each NDJSON command within the supported size limit."));
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        }

        auto request = Json::parse(line, nullptr, false);
        if (!request.is_object()) {
            response = interactive_failure("", "",
                                           host_status(openocean::ErrorCode::kJsonSyntax,
                                                       "interactive request must be a JSON object",
                                                       "stdin", "Send one JSON object per line."));
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        }

        if ((request.contains("id") && !request["id"].is_string()) ||
            (request.contains("command") && !request["command"].is_string())) {
            response = interactive_failure(
                "", "",
                host_status(
                    openocean::ErrorCode::kTypeMismatch,
                    "interactive id and command must be strings", "request",
                    "Send a string request id and command; the current host remains available."));
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        }
        const auto id = request.value("id", std::string{});
        const auto command = request.value("command", std::string{});
        if (id.empty()) {
            response = interactive_failure(
                "", command,
                host_status(openocean::ErrorCode::kFieldMissing, "interactive request requires id",
                            "id", "Provide a non-empty string request id."));
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        }
        if (command.empty()) {
            response =
                interactive_failure(id, "",
                                    host_status(openocean::ErrorCode::kFieldMissing,
                                                "interactive request requires command", "command",
                                                "Provide a supported host command."));
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        }

        if (command == "ping") {
            response =
                interactive_success(id, command,
                                    Json{{"host", "openocean_app_host"},
                                         {"mode", "interactive"},
                                         {"version", openocean::library_version().to_string()}});
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        }
        if (command == "shutdown") {
            response = interactive_success(id, command, Json{{"shutdown", true}});
            std::cout << response.dump() << "\n" << std::flush;
            return 0;
        }

        std::optional<Json> command_result;
        try {
            command_result = execute_command(engine, options.workspace_root, request);
        } catch (const Json::exception& error) {
            response = interactive_failure(
                id, command,
                host_status(openocean::ErrorCode::kTypeMismatch, error.what(), "request",
                            "Correct the field types and retry this request."));
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        } catch (const std::exception& error) {
            response = interactive_failure(
                id, command,
                host_status(openocean::ErrorCode::kInternal, error.what(), "command",
                            "Inspect this command failure; it was not reported as success."));
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        }
        if (!command_result.has_value()) {
            response = interactive_failure(
                id, command,
                host_status(openocean::ErrorCode::kInternal,
                            "interactive command produced no response", "command",
                            "Report this host bug with the command payload."));
        } else {
            response = interactive_response(id, command, std::move(*command_result));
        }
        std::cout << response.dump() << "\n" << std::flush;
    }
    return 0;
}

}  // namespace

int main(int argc, const char* const* argv) try {
    if (argc < 2) {
        print_usage(std::cerr);
        return 1;
    }

    const std::string command = argv[1];
    if (command == "--version") {
        std::cout << openocean::product_version_banner("openocean_app_host") << '\n';
        return 0;
    }
    if (command == "--help" || command == "-h") {
        print_usage(std::cout);
        return 0;
    }

    if (command == "contract") {
        if (argc != 3 || std::string_view(argv[2]) != "--json") {
            std::cerr << "contract requires --json\n";
            print_usage(std::cerr);
            return 1;
        }
        std::cout << control_contract_json().dump(2) << '\n';
        return 0;
    }

    if (command == "probe") {
        ProbeOptions options;
        std::string error;
        if (!parse_probe_args(argc, argv, options, error)) {
            std::cerr << error << "\n";
            print_usage(std::cerr);
            return 1;
        }
        return probe(options);
    }

    if (command == "scenario") {
        ScenarioOptions options;
        std::string error;
        if (!parse_scenario_args(argc, argv, options, error)) {
            std::cerr << error << "\n";
            print_usage(std::cerr);
            return 1;
        }
        return run_scenario(options);
    }

    if (command == "interactive") {
        InteractiveOptions options;
        std::string error;
        if (!parse_interactive_args(argc, argv, options, error)) {
            std::cerr << error << "\n";
            print_usage(std::cerr);
            return 1;
        }
        return run_interactive(options);
    }

    std::cerr << "unknown command: " << command << "\n";
    print_usage(std::cerr);
    return 1;
} catch (const std::exception& error) {
    std::cerr << "OpenOcean command failed: " << error.what() << '\n';
    return 1;
} catch (...) {
    std::cerr << "OpenOcean command failed with an unknown exception\n";
    return 1;
}
