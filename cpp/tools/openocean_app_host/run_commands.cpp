#include "host_internal.hpp"

namespace openocean::app_host {

std::optional<Json> run_commands(openocean::app::OpenOceanEngine& engine,
                                 const fs::path& workspace_root, const CommandRequest& command,
                                 CommandKind kind) {
    const auto name = command.value("command", std::string{});
    if (kind == CommandKind::kRunBlocking) {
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

    if (kind == CommandKind::kStartRun) {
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

    if (kind == CommandKind::kResumeRun) {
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

    if (kind == CommandKind::kRequestPause) {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        auto status = engine.request_pause(run_id, command.value("reason", std::string{}));
        if (!status.ok()) return command_failure(name, status);
        auto out = command_success(name);
        out["run_id"] = run_id;
        return out;
    }

    if (kind == CommandKind::kRequestCancel) {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        auto status = engine.request_cancel(run_id);
        if (!status.ok()) return command_failure(name, status);
        auto out = command_success(name);
        out["run_id"] = run_id;
        return out;
    }

    if (kind == CommandKind::kStartDebugRun) {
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

    if (kind == CommandKind::kDebugStatus || kind == CommandKind::kSetDebugBreakpoints ||
        kind == CommandKind::kSetDebugWatches || kind == CommandKind::kDebugContinue ||
        kind == CommandKind::kDebugStepInto || kind == CommandKind::kDebugStepOver ||
        kind == CommandKind::kDebugStepEvent || kind == CommandKind::kDebugCallStack ||
        kind == CommandKind::kDebugWatchValues || kind == CommandKind::kCloseDebugSession) {
        const auto id = command.value("debug_session_id", std::string{});
        if (id.empty())
            return command_failure(name, command_field_missing(name, "debug_session_id"));
        auto out = command_success(name);
        if (kind == CommandKind::kDebugStatus) {
            auto value = engine.debug_status(id);
            if (!value.ok()) return command_failure(name, value.status());
            out["debug"] = debug_status_json(value.value());
        } else if (kind == CommandKind::kSetDebugBreakpoints) {
            std::vector<openocean::debug::DebugBreakpoint> values;
            for (const auto& value : command.value("breakpoints", Json::array()))
                values.push_back(parse_debug_breakpoint(value));
            auto status = engine.set_debug_breakpoints(id, std::move(values));
            if (!status.ok()) return command_failure(name, status);
        } else if (kind == CommandKind::kSetDebugWatches) {
            std::vector<openocean::debug::DebugWatch> values;
            for (const auto& value : command.value("watches", Json::array()))
                values.push_back(parse_debug_watch(value));
            auto status = engine.set_debug_watches(id, std::move(values));
            if (!status.ok()) return command_failure(name, status);
        } else if (kind == CommandKind::kDebugCallStack) {
            auto stack = engine.debug_call_stack(id);
            if (!stack.ok()) return command_failure(name, stack.status());
            out["frames"] = Json::array();
            for (const auto& frame : stack.value())
                out["frames"].push_back(Json{{"frame_id", frame.frame_id},
                                             {"asset_id", frame.asset_id},
                                             {"asset_digest", frame.asset_digest},
                                             {"call_site_path", frame.call_site_path},
                                             {"current_node_id", frame.current_node_id},
                                             {"source_node_id", frame.source_node_id}});
        } else if (kind == CommandKind::kDebugWatchValues) {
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
            if (kind == CommandKind::kDebugContinue)
                status = engine.debug_continue(id);
            else if (kind == CommandKind::kDebugStepInto)
                status = engine.debug_step_into(id);
            else if (kind == CommandKind::kDebugStepOver)
                status = engine.debug_step_over(id);
            else if (kind == CommandKind::kDebugStepEvent)
                status = engine.debug_step_event(id);
            else
                status = engine.close_debug_session(id);
            if (!status.ok()) return command_failure(name, status);
        }
        out["debug_session_id"] = id;
        return out;
    }

    if (kind == CommandKind::kLanguageProgramStatus) {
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

    if (kind == CommandKind::kSubmitExternalEvent) {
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

    if (kind == CommandKind::kCloseExternalEventInput) {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        auto status = engine.close_external_event_input(run_id);
        if (!status.ok()) return command_failure(name, status);
        auto out = command_success(name);
        out["run_id"] = run_id;
        return out;
    }

    if (kind == CommandKind::kSimulationStatus) {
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

    if (kind == CommandKind::kBuildReport) {
        const auto snapshot = resolve_path(workspace_root, command, "snapshot");
        const auto report = resolve_path(workspace_root, command, "report");
        auto status = engine.build_report(snapshot, report);
        if (!status.ok()) return command_failure(name, status);
        auto out = command_success(name);
        out["snapshot_path"] = snapshot.string();
        out["report_path"] = report.string();
        return out;
    }

    if (kind == CommandKind::kEventsSince) {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        const auto sequence = command.value("sequence", std::uint64_t{0});
        const auto limit = command.value("limit", std::size_t{500});
        auto events = engine.events_since(run_id, sequence, limit);
        if (events.is_error()) return command_failure(name, events.status());
        auto out = command_success(name);
        out["event_count"] = events.value().events.size();
        out["dropped_count"] = events.value().dropped_count;
        out["next_sequence"] = events.value().next_sequence;
        out["exhausted"] = events.value().exhausted;
        out["events"] = Json::array();
        for (const auto& event : events.value().events) {
            out["events"].push_back(event_json(event));
        }
        return out;
    }

    if (kind == CommandKind::kTraceSummary || kind == CommandKind::kTraceEvents) {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        if (kind == CommandKind::kTraceSummary) {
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

    if (kind == CommandKind::kRunStatus || kind == CommandKind::kRunStatusLight) {
        const auto run_id = command.value("run_id", std::string{});
        if (run_id.empty()) return command_failure(name, command_field_missing(name, "run_id"));
        auto status = engine.run_status(run_id);
        if (status.is_error()) return command_failure(name, status.status());
        auto out = command_success(name);
        if (kind == CommandKind::kRunStatusLight) {
            const auto& value = status.value();
            out["result"] =
                Json{{"session_id", value.session_id},
                     {"run_id", value.run_id},
                     {"lifecycle", std::string(openocean::app::to_string(value.lifecycle))},
                     {"stage", std::string(openocean::api::to_string(value.stage))},
                     {"status", std::string(openocean::api::to_string(value.status))},
                     {"snapshot_path", value.snapshot_path.string()},
                     {"report_path", value.report_path.string()},
                     {"trace_path", value.trace_path.string()},
                     {"event_count", value.event_count},
                     {"diagnostic_count", value.diagnostics.size()},
                     {"diagnostics_deferred", !value.diagnostics.empty()},
                     {"execution",
                      Json{{"total_tasks", value.execution.total_tasks},
                           {"succeeded", value.execution.succeeded},
                           {"failed", value.execution.failed},
                           {"cancelled", value.execution.cancelled},
                           {"paused", value.execution.paused},
                           {"skipped_by_cache", value.execution.skipped_by_cache},
                           {"skipped_by_resume", value.execution.skipped_by_resume},
                           {"skipped_by_control", value.execution.skipped_by_control},
                           {"handled_failures", value.execution.handled_failures},
                           {"completed_with_recovery", value.execution.completed_with_recovery},
                           {"all_succeeded", value.execution.all_succeeded}}}};
        } else
            out["result"] = run_status_json(status.value());
        out["result"]["faults"] = Json::array();
        for (const auto& fault : engine.faults())
            if (fault.value("run_id", std::string{}) == run_id)
                out["result"]["faults"].push_back(Json(fault));
        out["run_ok"] = status.value().ok();
        return out;
    }

    if (kind == CommandKind::kResourceStatus) {
        auto out = command_success(name);
        const auto status = engine.resource_status();
        const auto resources = resource_status_json(status);
        for (const auto& [key, value] : resources.items()) out[key] = value;
        return out;
    }
    return std::nullopt;
}

}  // namespace openocean::app_host
