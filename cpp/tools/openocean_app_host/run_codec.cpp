#include "host_internal.hpp"

namespace openocean::app_host {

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
        {"stage_timings_us", status.stage_timings_us},
        {"compile_cache_hit", status.compile_cache_hit},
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

[[nodiscard]] openocean::app::RunOptions run_options_from_command(const fs::path& workspace_root,
                                                                  const CommandRequest& command) {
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

[[nodiscard]] openocean::debug::DebugSessionConfig parse_debug_config(
    const CommandRequest& command) {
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

}  // namespace openocean::app_host
