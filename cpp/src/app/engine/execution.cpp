#include "execution.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "../composite_package_service.hpp"
#include "bindings.hpp"
#include "catalog.hpp"
#include "diagnostics.hpp"
#include "document.hpp"
#include "observation.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/command/command_runtime.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/nodes/builtin_nodes.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/process/protocol_worker_runtime.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"
#include "openocean/resource/scope_guard.hpp"
#include "preparation.hpp"
#include "projects.hpp"
#include "resources.hpp"
#include "run_pipeline.hpp"
#include "sessions.hpp"
#include "snapshot.hpp"
#include "templates.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<RunHandle> RunService::start_run(const std::string& session_id, RunOptions options) {
    reap_completed_workers();
    blueprint::BlueprintDocument document;
    std::shared_ptr<RunRecord> run;
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto begin = begin_run_locked(session_id, options, document);
        if (begin.is_error()) return Result<RunHandle>::Error(begin.status());
        run = std::move(begin).value();
    }

    const auto run_id = options.run_id;
    try {
        run->worker = std::thread([this, session_id, run, document = std::move(document),
                                   options = std::move(options)]() mutable noexcept {
            try {
                (void)execute_run_safely(session_id, run, std::move(document), options);
            } catch (...) {
                emergency_fail(run);
            }
        });
    } catch (const std::exception& error) {
        EngineRunStatus failed;
        try {
            failed = fail_run(run, std::string("unable to launch run thread: ") + error.what());
        } catch (...) {
            emergency_fail(run);
            throw;
        }
        return Result<RunHandle>::Error(app_status(ErrorCode::kResourceExhausted,
                                                   failed.diagnostics.back().message, "run.worker",
                                                   "Release resources before retrying."));
    }
    return Result<RunHandle>::Ok(RunHandle{session_id, run_id});
}

Result<RunHandle> RunService::start_debug_run(const std::string& session_id,
                                              debug::DebugSessionConfig debug_config,
                                              RunOptions options) {
    if (options.run_id.empty()) options.run_id = make_run_id(session_id);
    if (debug_config.debug_session_id.empty())
        debug_config.debug_session_id = "debug." + options.run_id;
    debug_config.run_id = options.run_id;
    options.debug_config = std::move(debug_config);
    return start_run(session_id, std::move(options));
}

Result<EngineRunStatus> RunService::run_blocking(const std::string& session_id,
                                                 RunOptions options) {
    reap_completed_workers();
    blueprint::BlueprintDocument document;
    std::shared_ptr<RunRecord> run;
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto begin = begin_run_locked(session_id, options, document);
        if (begin.is_error()) return Result<EngineRunStatus>::Error(begin.status());
        run = std::move(begin).value();
    }
    auto status = execute_run_safely(session_id, run, std::move(document), options);
    return Result<EngineRunStatus>::Ok(std::move(status));
}

Result<RunHandle> RunService::resume_run(const std::string& session_id, RunOptions options) {
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = sessions.entries.find(lookup_session_id(session_id));
        if (it == sessions.entries.end()) {
            return Result<RunHandle>::Error(
                app_status(ErrorCode::kInvalidArgument, "session does not exist: " + session_id,
                           "session_id", "Create a session before resuming."));
        }
        if (it->second.summary.lifecycle != SessionLifecycle::kPaused) {
            return Result<RunHandle>::Error(
                app_status(ErrorCode::kInvalidArgument, "resume requires a paused session",
                           "session.lifecycle", "Resume only from a paused RunSnapshot."));
        }
        if (options.resume_snapshot_path.empty()) {
            options.resume_snapshot_path = it->second.summary.last_snapshot_path;
        }
    }
    return start_run(session_id, std::move(options));
}

Status RunService::request_pause(const std::string& run_id, std::string reason) {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = runs.find(lookup_run_id(run_id));
    if (it == runs.end() || !it->second->control) {
        return app_status(ErrorCode::kInvalidArgument, "run does not exist: " + run_id, "run_id",
                          "Pause only an active run created by the engine.");
    }
    if (!running(it->second->status.lifecycle)) return Status::Ok();
    it->second->control->request_pause(std::move(reason));
    it->second->status.lifecycle = SessionLifecycle::kPausing;
    return Status::Ok();
}

Status RunService::request_cancel(const std::string& run_id) {
    std::unique_lock<std::mutex> lock(mutex);
    auto it = runs.find(lookup_run_id(run_id));
    if (it == runs.end() || !it->second->control) {
        return app_status(ErrorCode::kInvalidArgument, "run does not exist: " + run_id, "run_id",
                          "Cancel only an active run created by the engine.");
    }
    const auto record = it->second;
    auto& run = *record;
    if (run.status.lifecycle == SessionLifecycle::kPaused) {
        const auto owner = sessions.entries.find(lookup_session_id(run.status.session_id));
        if (run.checkpoint_transition || owner == sessions.entries.end() ||
            owner->second.transaction_in_progress || owner->second.edit_in_progress ||
            owner->second.summary.lifecycle != SessionLifecycle::kPaused ||
            owner->second.summary.last_snapshot_path != run.status.snapshot_path) {
            return app_status(ErrorCode::kResourceExhausted,
                              "checkpoint has concurrent session work", "run.checkpoint",
                              "Cancel only the current paused session checkpoint.");
        }
        owner->second.transaction_in_progress = true;
        run.checkpoint_transition = true;
        resource::ScopeGuard reservation([&]() noexcept {
            if (!lock.owns_lock()) lock.lock();
            run.checkpoint_transition = false;
            const auto session = sessions.entries.find(lookup_session_id(run.status.session_id));
            if (session != sessions.entries.end()) session->second.transaction_in_progress = false;
        });
        const auto snapshot_path = run.status.snapshot_path;
        lock.unlock();
        provenance::ProvenanceWriter writer;
        auto snapshot = writer.read_json(snapshot_path);
        if (!snapshot.ok()) return snapshot.status();
        snapshot.value().metadata.outcome = provenance::RunOutcome::kCancelled;
        snapshot.value().attributes["checkpoint.abandoned"] = "true";
        auto saved = writer.write_json(snapshot.value(), snapshot_path);
        if (!saved.ok()) return saved;
        lock.lock();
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
        append_event_locked(record, event);
        const auto session = sessions.entries.find(lookup_session_id(run.status.session_id));
        if (session != sessions.entries.end() &&
            session->second.summary.lifecycle == SessionLifecycle::kPaused &&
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

Status RunService::set_debug_breakpoints(const std::string& id,
                                         std::vector<debug::DebugBreakpoint> values) {
    std::shared_ptr<debug::DebugController> controller;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& [_, run] : runs)
            if (run->debug_controller && run->debug_session_id == id) {
                controller = run->debug_controller;
                break;
            }
    }
    return controller ? controller->set_breakpoints(std::move(values))
                      : app_status(ErrorCode::kInvalidArgument, "debug session does not exist",
                                   "debug_session_id", "Use an active debug session id.");
}

Status RunService::set_debug_watches(const std::string& id, std::vector<debug::DebugWatch> values) {
    std::shared_ptr<debug::DebugController> controller;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& [_, run] : runs)
            if (run->debug_controller && run->debug_session_id == id) {
                controller = run->debug_controller;
                break;
            }
    }
    return controller ? controller->set_watches(std::move(values))
                      : app_status(ErrorCode::kInvalidArgument, "debug session does not exist",
                                   "debug_session_id", "Use an active debug session id.");
}

Status RunService::debug_continue(const std::string& id) {
    std::shared_ptr<debug::DebugController> controller;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& [_, run] : runs)
            if (run->debug_controller && run->debug_session_id == id) {
                controller = run->debug_controller;
                break;
            }
    }
    return controller ? controller->continue_execution()
                      : app_status(ErrorCode::kInvalidArgument, "debug session does not exist",
                                   "debug_session_id", "Use an active debug session id.");
}

Status RunService::debug_step_into(const std::string& id) {
    std::shared_ptr<debug::DebugController> controller;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& [_, run] : runs)
            if (run->debug_controller && run->debug_session_id == id) {
                controller = run->debug_controller;
                break;
            }
    }
    return controller ? controller->step_into()
                      : app_status(ErrorCode::kInvalidArgument, "debug session does not exist",
                                   "debug_session_id", "Use an active debug session id.");
}

Status RunService::debug_step_over(const std::string& id) {
    std::shared_ptr<debug::DebugController> controller;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& [_, run] : runs)
            if (run->debug_controller && run->debug_session_id == id) {
                controller = run->debug_controller;
                break;
            }
    }
    return controller ? controller->step_over()
                      : app_status(ErrorCode::kInvalidArgument, "debug session does not exist",
                                   "debug_session_id", "Use an active debug session id.");
}

Status RunService::debug_step_event(const std::string& id) {
    std::shared_ptr<debug::DebugController> controller;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& [_, run] : runs)
            if (run->debug_controller && run->debug_session_id == id) {
                controller = run->debug_controller;
                break;
            }
    }
    return controller ? controller->step_event()
                      : app_status(ErrorCode::kInvalidArgument, "debug session does not exist",
                                   "debug_session_id", "Use an active debug session id.");
}

Status RunService::close_debug_session(const std::string& id) {
    std::shared_ptr<debug::DebugController> controller;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& [_, run] : runs)
            if (run->debug_controller && run->debug_session_id == id) {
                controller = run->debug_controller;
                break;
            }
    }
    return controller ? controller->cancel()
                      : app_status(ErrorCode::kInvalidArgument, "debug session does not exist",
                                   "debug_session_id", "Use an active debug session id.");
}

Status RunService::submit_external_event(const std::string& run_id,
                                         simulation::SimulationEvent event) {
    std::shared_ptr<simulation::SimulationEventControl> control;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = runs.find(lookup_run_id(run_id));
        if (it == runs.end() || !it->second->simulation_control ||
            !running(it->second->status.lifecycle)) {
            return app_status(ErrorCode::kInvalidArgument,
                              "run does not accept external simulation events: " + run_id, "run_id",
                              "Submit events only while a simulation run is active.");
        }
        control = it->second->simulation_control;
    }
    return control->submit(std::move(event));
}

Status RunService::close_external_event_input(const std::string& run_id) {
    std::lock_guard<std::mutex> lock(mutex);
    const auto it = runs.find(lookup_run_id(run_id));
    if (it == runs.end() || !it->second->simulation_control) {
        return app_status(ErrorCode::kInvalidArgument,
                          "run does not have simulation input: " + run_id, "run_id",
                          "Close input only for a run created by the engine.");
    }
    it->second->simulation_control->close();
    return Status::Ok();
}

[[nodiscard]] resource::ResourceObservation RunService::observe_resources_locked() const {
    resource::ResourceObservation observation;
    observation.active_runs = active_runs;
    const auto thread_stats = resources.engine_threads.stats();
    observation.queued_thread_tasks =
        thread_stats.global_queue_size + thread_stats.total_local_queue_size;
    observation.active_thread_tasks =
        thread_stats.active_cpu_workers + thread_stats.active_io_workers;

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
    observation.shared_bytes = resources.artifact_budget->bytes();
    const auto total_workers = resources.worker_budget->stats().active_workers;
    observation.active_process_workers = total_workers >= observation.idle_process_workers
                                             ? total_workers - observation.idle_process_workers
                                             : 0;

    return observation;
}

void RunService::sample_resources_locked(std::string label) const {
    (void)resource_ledger.record(std::move(label), observe_resources_locked());
}

void RunService::append_event_locked(const std::shared_ptr<RunRecord>& run,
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

[[nodiscard]] EngineRunStatus RunService::execute_run(const std::string& session_id,
                                                      const std::shared_ptr<RunRecord>& run,
                                                      blueprint::BlueprintDocument document,
                                                      const RunOptions& options) {
    const auto run_id = options.run_id;
    RunExecutionSinks sinks;
    sinks.event = [this, run](const runtime::ExecutionEvent& event) {
        std::lock_guard lock(mutex);
        append_event_locked(run, event);
        sample_resources_locked("runtime.event");
    };
    sinks.simulation = [this, run](const simulation::SimulationStatus& status) {
        std::lock_guard lock(mutex);
        run->status.simulation = status;
    };
    auto result =
        execute_prepared_document(config, preparation, run, std::move(document), options, sinks);
    const auto lifecycle = lifecycle_from_result(result);
    if (run->debug_controller) {
        run->debug_controller->complete(result.ok(),
                                        result.ok() ? std::string{} : "debug run failed");
    }
    std::optional<resource::FailureArtifactReport> failure_artifacts;
    if (lifecycle == SessionLifecycle::kFailed) {
        auto materialized = resource::finalize_failure_resources(
            run->resources->temp_resources, config.snapshot_root / (run_id + ".failure_artifacts"));
        if (materialized.ok()) {
            failure_artifacts = std::move(materialized).value();
        } else {
            result.diagnostics.push_back(diagnostics::Diagnostic::error(
                "OO-APP-ENGINE-FAILURE-ARTIFACT-001", materialized.status().message()));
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
    const auto cleanup_status = run->resources->temp_resources.cleanup_status();
    if (!cleanup_status.ok()) {
        result.status = api::RunnerStatus::kRuntimeFailed;
        result.diagnostics.push_back(diagnostics::Diagnostic::from_status(cleanup_status));
        std::lock_guard lock(mutex);
        cleanup_fault = true;
    }

    EngineRunStatus final_status;
    final_status.session_id = session_id;
    final_status.run_id = run_id;
    final_status.lifecycle = cleanup_status.ok() ? lifecycle : SessionLifecycle::kFailed;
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

        --active_runs;
        run->resources_drained = true;
        sample_resources_locked("run.finished");
        final_status.resources = resource_ledger.summary();
        final_status.event_count = run->events.size();
        final_status.dropped_event_count = run->dropped_events;
    }

    Status resource_status = Status::Ok();
    std::error_code snapshot_ec;
    if (std::filesystem::is_regular_file(options.snapshot_path, snapshot_ec) && !snapshot_ec) {
        resource_status = append_resource_facts(options.snapshot_path, final_status.resources);
        if (resource_status.ok() && run->debug_controller) {
            resource_status = append_debug_facts(options.snapshot_path, *run->debug_controller);
        }
        if (resource_status.ok() && failure_artifacts.has_value()) {
            resource_status =
                append_failure_artifact_facts(options.snapshot_path, *failure_artifacts);
        }
    }
    if (!resource_status.ok()) {
        final_status.lifecycle = SessionLifecycle::kFailed;
        final_status.status = api::RunnerStatus::kSnapshotFailed;
        final_status.diagnostics.push_back(diagnostics::Diagnostic::error(
            "OO-APP-ENGINE-RESOURCE-SNAPSHOT-001", resource_status.message()));
    }

    if (options.write_report && result.ok()) {
        auto report_status = write_report_from_snapshot(options.snapshot_path, options.report_path);
        if (!report_status.ok()) {
            final_status.lifecycle = SessionLifecycle::kFailed;
            final_status.status = api::RunnerStatus::kSnapshotFailed;
            final_status.diagnostics.push_back(diagnostics::Diagnostic::error(
                "OO-APP-ENGINE-REPORT-001", report_status.message()));
        }
    }

    std::shared_ptr<RunResourceBundle> retired_resources;
    std::shared_ptr<ProjectHandle> retired_project;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (run->admission_owned) {
            --admitted_runs;
            run->admission_owned = false;
        }
        run->status = final_status;
        if (cleanup_status.ok()) {
            retired_resources = std::move(run->resources);
            retired_project = std::move(run->prepared_project);
        }

        if (auto session_it = sessions.entries.find(lookup_session_id(session_id));
            session_it != sessions.entries.end()) {
            session_it->second.summary.lifecycle = final_status.lifecycle;
            session_it->second.summary.active_run_id.clear();
            session_it->second.summary.last_snapshot_path = final_status.snapshot_path;
        }
    }
    return final_status;
}

[[nodiscard]] Result<std::shared_ptr<RunRecord>> RunService::begin_run_locked(
    const std::string& session_id, RunOptions& options, blueprint::BlueprintDocument& document) {
    if (cleanup_fault)
        return Result<std::shared_ptr<RunRecord>>::Error(
            app_status(ErrorCode::kResourceExhausted, "engine cleanup requires reconciliation",
                       "run.admission",
                       "Preserve failed resources and recreate the engine after reconciliation."));
    if (maintenance_active)
        return Result<std::shared_ptr<RunRecord>>::Error(
            app_status(ErrorCode::kResourceExhausted, "plugin store maintenance is active",
                       "run.admission", "Retry after the current plugin operation completes."));
    auto session_it = sessions.entries.find(lookup_session_id(session_id));
    if (session_it == sessions.entries.end()) {
        return Result<std::shared_ptr<RunRecord>>::Error(
            app_status(ErrorCode::kInvalidArgument, "session does not exist: " + session_id,
                       "session_id", "Create a session before starting a run."));
    }
    if (session_it->second.transaction_in_progress || session_it->second.edit_in_progress)
        return Result<std::shared_ptr<RunRecord>>::Error(app_status(
            ErrorCode::kResourceExhausted, "session has an authoring transaction",
            "session.lifecycle", "Wait for the edit transaction to finish before starting a run."));
    if (running(session_it->second.summary.lifecycle)) {
        return Result<std::shared_ptr<RunRecord>>::Error(
            app_status(ErrorCode::kInvalidArgument, "session already has an active run",
                       "session.lifecycle", "Wait, pause/cancel, or use a different session."));
    }
    if (admitted_runs >= config.max_concurrent_runs) {
        return Result<std::shared_ptr<RunRecord>>::Error(app_status(
            ErrorCode::kResourceExhausted, "engine concurrent run limit reached",
            "max_concurrent_runs", "Wait for an active run to finish or raise the engine limit."));
    }

    if (options.run_id.empty()) options.run_id = make_run_id(session_id);
    if (!valid_id(options.run_id)) {
        return Result<std::shared_ptr<RunRecord>>::Error(
            app_status(ErrorCode::kInvalidArgument, "run id is invalid", "run_id",
                       "Use letters, digits, dot, dash or underscore."));
    }
    if (runs.contains(lookup_run_id(options.run_id)))
        return Result<std::shared_ptr<RunRecord>>::Error(
            app_status(ErrorCode::kInvalidArgument, "run id was already used: " + options.run_id,
                       "run_id", "Use a new run id; existing run history is immutable."));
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
    run->emergency_diagnostics.push_back(diagnostics::Diagnostic::error(
        "OO-APP-RUN-EMERGENCY-001",
        "Run failed during exception recovery; resource reconciliation required"));
    try {
        run->resources = std::make_shared<RunResourceBundle>(
            config, resources.engine_threads, resources.artifact_budget, resources.worker_budget);
    } catch (const std::exception&) {
        return Result<std::shared_ptr<RunRecord>>::Error(
            app_status(ErrorCode::kResourceExhausted, "unable to allocate run infrastructure",
                       "run.resources", "Reduce concurrent runs or available worker counts."));
    }
    run->control = std::make_shared<runtime::RunControl>();
    run->simulation_control = std::make_shared<simulation::SimulationEventControl>();
    if (options.debug_config.has_value()) {
        options.debug_config->run_id = options.run_id;
        run->debug_session_id = options.debug_config->debug_session_id;
        auto controller = debug::DebugController::create(*options.debug_config);
        if (!controller.ok()) return Result<std::shared_ptr<RunRecord>>::Error(controller.status());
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

    run->prepared_binding = session_it->second.project_binding;
    if (run->prepared_binding) {
        const auto found = projects.entries.find(run->prepared_binding->project_id);
        if (found != projects.entries.end()) run->prepared_project = found->second;
    }
    document = session_it->second.document;
    auto previous_summary = session_it->second.summary;
    auto next_summary = previous_summary;
    next_summary.lifecycle = SessionLifecycle::kRunning;
    next_summary.active_run_id = options.run_id;
    runs.emplace(contracts::RunId(options.run_id), run);
    session_it->second.summary = std::move(next_summary);
    ++active_runs;
    ++admitted_runs;
    run->admission_owned = true;
    try {
        sample_resources_locked("run.started");
    } catch (...) {
        --active_runs;
        --admitted_runs;
        run->admission_owned = false;
        session_it->second.summary = std::move(previous_summary);
        runs.erase(lookup_run_id(options.run_id));
        throw;
    }
    return Result<std::shared_ptr<RunRecord>>::Ok(std::move(run));
}

RunService::~RunService() {
    // Destruction requires external callers to have stopped using the engine.
    // Run workers update records but never insert/erase registry entries.
    // Cancel every run before joining any; avoid allocating a temporary thread list.
    for (const auto& [unused, run] : runs) {
        (void)unused;
        if (run->control) run->control->request_cancel();
        try {
            if (run->debug_controller) (void)run->debug_controller->cancel();
        } catch (...) {
            emergency_fail(run);
        }
        if (run->simulation_control) run->simulation_control->close();
    }
    for (const auto& [unused, run] : runs) {
        (void)unused;
        if (run->worker.joinable()) run->worker.join();
    }
}

Status RunService::begin_maintenance() {
    std::lock_guard lock(mutex);
    if (admitted_runs != 0U || maintenance_active)
        return app_status(ErrorCode::kRuntimeError,
                          "plugin store maintenance conflicts with active work",
                          "engine.active_runs",
                          "Wait for active runs or the current plugin operation to complete.");
    maintenance_active = true;
    return Status::Ok();
}
void RunService::end_maintenance() noexcept {
    std::lock_guard lock(mutex);
    maintenance_active = false;
}
EngineRunStatus RunService::execute_run_safely(const std::string& session_id,
                                               const std::shared_ptr<RunRecord>& run,
                                               blueprint::BlueprintDocument document,
                                               const RunOptions& options) {
    try {
        return execute_run(session_id, run, std::move(document), options);
    } catch (...) {
        try {
            return fail_run(run, "unhandled run failure");
        } catch (...) {
            emergency_fail(run);
            throw;
        }
    }
}
EngineRunStatus RunService::fail_run(const std::shared_ptr<RunRecord>& run, std::string message) {
    if (run->control) run->control->request_cancel();
    if (run->simulation_control) run->simulation_control->close();
    if (run->debug_controller) (void)run->debug_controller->cancel();
    // Potentially blocking cleanup never holds the Engine coordination gate.
    if (run->resources) {
        run->resources->process_pool.shutdown();
        run->resources->shared_artifacts.shutdown();
        run->resources->temp_resources.force_release_all();
    }
    const auto owner_cleanup =
        run->resources ? run->resources->temp_resources.cleanup_status() : Status::Ok();
    std::lock_guard lock(mutex);
    if (!owner_cleanup.ok()) cleanup_fault = true;
    if (run->admission_owned) {
        --admitted_runs;
        run->admission_owned = false;
    }
    if (!run->resources_drained) {
        --active_runs;
        run->resources_drained = true;
    }
    run->status.lifecycle = SessionLifecycle::kFailed;
    run->status.status = api::RunnerStatus::kRuntimeFailed;
    run->status.execution.all_succeeded = false;
    run->status.diagnostics.push_back(
        diagnostics::Diagnostic::error("OO-APP-RUN-EXCEPTION-001", std::move(message)));
    auto session = sessions.entries.find(lookup_session_id(run->status.session_id));
    if (session != sessions.entries.end() &&
        session->second.summary.active_run_id == run->status.run_id) {
        session->second.summary.lifecycle = SessionLifecycle::kFailed;
        session->second.summary.active_run_id.clear();
    }
    sample_resources_locked("run.exception");
    run->status.resources = resource_ledger.summary();
    return run->status;
}

void RunService::reap_completed_workers() {
    std::vector<std::thread> completed;
    {
        std::lock_guard lock(mutex);
        completed.reserve(runs.size());
        for (auto& [unused, run] : runs) {
            (void)unused;
            if (!run->admission_owned && run->worker.joinable())
                completed.push_back(std::move(run->worker));
        }
    }
    for (auto& worker : completed) worker.join();
}
void RunService::emergency_fail(const std::shared_ptr<RunRecord>& run) noexcept {
    // Never abandon the rest of owned cleanup because one cleanup operation threw.
    try {
        if (run->control) run->control->request_cancel();
    } catch (...) {
    }
    try {
        if (run->simulation_control) run->simulation_control->close();
    } catch (...) {
    }
    try {
        if (run->debug_controller) (void)run->debug_controller->cancel();
    } catch (...) {
    }
    if (run->resources) {
        try {
            run->resources->process_pool.shutdown();
        } catch (...) {
        }
        try {
            run->resources->shared_artifacts.shutdown();
        } catch (...) {
        }
        try {
            run->resources->temp_resources.force_release_all();
        } catch (...) {
        }
    }
    std::lock_guard lock(mutex);
    cleanup_fault =
        true;  // Observable poison: zero counters alone cannot certify successful cleanup.
    if (run->admission_owned) {
        --admitted_runs;
        run->admission_owned = false;
    }
    if (!run->resources_drained) {
        --active_runs;
        run->resources_drained = true;
    }
    run->status.lifecycle = SessionLifecycle::kFailed;
    run->status.status = api::RunnerStatus::kRuntimeFailed;
    run->status.execution.all_succeeded = false;
    if (!run->emergency_diagnostics.empty())
        run->status.diagnostics.swap(run->emergency_diagnostics);
    auto session = sessions.entries.find(lookup_session_id(run->status.session_id));
    if (session != sessions.entries.end() &&
        session->second.summary.active_run_id == run->status.run_id) {
        session->second.summary.lifecycle = SessionLifecycle::kFailed;
        session->second.summary.active_run_id.clear();
    }
}

}  // namespace openocean::app::engine
