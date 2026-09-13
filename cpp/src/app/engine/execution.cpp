#include "openocean/app/openocean_engine.hpp"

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

#include "diagnostics.hpp"
#include "snapshot.hpp"
#include "document.hpp"
#include "catalog.hpp"
#include "resources.hpp"
#include "templates.hpp"
#include "bindings.hpp"
#include "preparation.hpp"
#include "sessions.hpp"
#include "projects.hpp"
#include "execution.hpp"
#include "observation.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<RunHandle> RunService::start_run(const std::string& session_id, RunOptions options) {
    blueprint::BlueprintDocument document;
    std::shared_ptr<RunRecord> run;
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto begin = begin_run_locked(session_id, options, document);
        if (begin.is_error()) return Result<RunHandle>::Error(begin.status());
        run = std::move(begin).value();
    }

    const auto run_id = options.run_id;
    run->worker = std::thread([this, session_id, run, document = std::move(document),
                               options = std::move(options)]() mutable {
        (void)execute_run(session_id, run, std::move(document), options);
    });
    return Result<RunHandle>::Ok(RunHandle{session_id, run_id});
}

Result<RunHandle> RunService::start_debug_run(const std::string& session_id,
                                                   debug::DebugSessionConfig debug_config,
                                                   RunOptions options) {
    if (options.run_id.empty()) options.run_id = make_run_id(session_id);
    if (debug_config.debug_session_id.empty()) debug_config.debug_session_id = "debug." + options.run_id;
    debug_config.run_id = options.run_id;
    options.debug_config = std::move(debug_config);
    return start_run(session_id, std::move(options));
}

Result<EngineRunStatus> RunService::run_blocking(const std::string& session_id,
                                                      RunOptions options) {
    blueprint::BlueprintDocument document;
    std::shared_ptr<RunRecord> run;
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto begin = begin_run_locked(session_id, options, document);
        if (begin.is_error()) return Result<EngineRunStatus>::Error(begin.status());
        run = std::move(begin).value();
    }
    auto status = execute_run(session_id, run, std::move(document), options);
    return Result<EngineRunStatus>::Ok(std::move(status));
}

Result<RunHandle> RunService::resume_run(const std::string& session_id, RunOptions options) {
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = sessions.entries.find(session_id);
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
    auto it = runs.find(run_id);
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
    std::lock_guard<std::mutex> lock(mutex);
    auto it = runs.find(run_id);
    if (it == runs.end() || !it->second->control) {
        return app_status(ErrorCode::kInvalidArgument, "run does not exist: " + run_id, "run_id",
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
        append_event_locked(it->second, event);
        const auto session = sessions.entries.find(run.status.session_id);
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
            if (run->debug_controller && run->debug_controller->status().debug_session_id == id) {
                controller = run->debug_controller;
                break;
            }
    }
    return controller ? controller->set_breakpoints(std::move(values))
                      : app_status(ErrorCode::kInvalidArgument, "debug session does not exist",
                                   "debug_session_id", "Use an active debug session id.");
}

Status RunService::set_debug_watches(const std::string& id,
                                          std::vector<debug::DebugWatch> values) {
    std::shared_ptr<debug::DebugController> controller;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& [_, run] : runs)
            if (run->debug_controller && run->debug_controller->status().debug_session_id == id) {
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
                if (run->debug_controller &&                                                 
                    run->debug_controller->status().debug_session_id == id) {                
                    controller = run->debug_controller;                                      
                    break;                                                                   
                }                                                                            
        }                                                                                    
        return controller                                                                    
                   ? controller->continue_execution()                                         
                   : app_status(ErrorCode::kInvalidArgument, "debug session does not exist", 
                                "debug_session_id", "Use an active debug session id.");      
    }

Status RunService::debug_step_into(const std::string& id) {                             
        std::shared_ptr<debug::DebugController> controller;                                  
        {                                                                                    
            std::lock_guard<std::mutex> lock(mutex);                                  
            for (const auto& [_, run] : runs)                                         
                if (run->debug_controller &&                                                 
                    run->debug_controller->status().debug_session_id == id) {                
                    controller = run->debug_controller;                                      
                    break;                                                                   
                }                                                                            
        }                                                                                    
        return controller                                                                    
                   ? controller->step_into()                                         
                   : app_status(ErrorCode::kInvalidArgument, "debug session does not exist", 
                                "debug_session_id", "Use an active debug session id.");      
    }

Status RunService::debug_step_over(const std::string& id) {                             
        std::shared_ptr<debug::DebugController> controller;                                  
        {                                                                                    
            std::lock_guard<std::mutex> lock(mutex);                                  
            for (const auto& [_, run] : runs)                                         
                if (run->debug_controller &&                                                 
                    run->debug_controller->status().debug_session_id == id) {                
                    controller = run->debug_controller;                                      
                    break;                                                                   
                }                                                                            
        }                                                                                    
        return controller                                                                    
                   ? controller->step_over()                                         
                   : app_status(ErrorCode::kInvalidArgument, "debug session does not exist", 
                                "debug_session_id", "Use an active debug session id.");      
    }

Status RunService::debug_step_event(const std::string& id) {                             
        std::shared_ptr<debug::DebugController> controller;                                  
        {                                                                                    
            std::lock_guard<std::mutex> lock(mutex);                                  
            for (const auto& [_, run] : runs)                                         
                if (run->debug_controller &&                                                 
                    run->debug_controller->status().debug_session_id == id) {                
                    controller = run->debug_controller;                                      
                    break;                                                                   
                }                                                                            
        }                                                                                    
        return controller                                                                    
                   ? controller->step_event()                                         
                   : app_status(ErrorCode::kInvalidArgument, "debug session does not exist", 
                                "debug_session_id", "Use an active debug session id.");      
    }

Status RunService::close_debug_session(const std::string& id) {                             
        std::shared_ptr<debug::DebugController> controller;                                  
        {                                                                                    
            std::lock_guard<std::mutex> lock(mutex);                                  
            for (const auto& [_, run] : runs)                                         
                if (run->debug_controller &&                                                 
                    run->debug_controller->status().debug_session_id == id) {                
                    controller = run->debug_controller;                                      
                    break;                                                                   
                }                                                                            
        }                                                                                    
        return controller                                                                    
                   ? controller->cancel()                                         
                   : app_status(ErrorCode::kInvalidArgument, "debug session does not exist", 
                                "debug_session_id", "Use an active debug session id.");      
    }

Status RunService::submit_external_event(const std::string& run_id,
                                              simulation::SimulationEvent event) {
    std::shared_ptr<simulation::SimulationEventControl> control;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = runs.find(run_id);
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
    const auto it = runs.find(run_id);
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
            const auto session = sessions.entries.find(session_id);
            if (session != sessions.entries.end()) project_binding = session->second.project_binding;
            if (project_binding.has_value()) {
                const auto project = projects.entries.find(project_binding->project_id);
                if (project != projects.entries.end()) project_handle = project->second;
            }
        }

        api::RunnerResult result;
        result.stage = api::RunnerStage::kRequestValidation;
        result.status = api::RunnerStatus::kRuntimeFailed;

        std::vector<PreparedComposite> composites;
        auto dir_status = preparation.resolve_composite_nodes(graph, composites);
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
        if (dir_status.ok())
            dir_status = ensure_directory(config.process_pool_root, "process_pool_root");
        if (!dir_status.ok()) {
            if (composite_resolved) {
                result.diagnostics.push_back(
                    diagnostics::Diagnostic::error("OO-APP-ENGINE-DIR-001", dir_status.message()));
                result.status = api::RunnerStatus::kInvalidRequest;
            }
        } else {
            auto& artifact_store = run->resources->shared_artifacts;
            auto& pool = run->resources->process_pool;
            runtime::NodeExecutorRegistry executors;
            simulation::StatefulExecutorFactoryRegistry stateful_executors;

            auto socket_diagnostics = preparation.validate_socket_graph(graph, payloads);
            if (!socket_diagnostics.empty()) {
                result.diagnostics = std::move(socket_diagnostics);
                result.status = api::RunnerStatus::kInvalidRequest;
                result.stage = api::RunnerStage::kRequestValidation;
            } else {
                auto runtime_status =
                    preparation.prepare_runtime(run_id, graph, payloads, artifact_store, pool, executors,
                                    stateful_executors, run->control->cancellation_token());
                if (!runtime_status.ok()) {
                    result.diagnostics.push_back(diagnostics::Diagnostic::error(
                        "OO-APP-ENGINE-RUNTIME-001", runtime_status.message()));
                    result.status = api::RunnerStatus::kInvalidRequest;
                    result.stage = api::RunnerStage::kRequestValidation;
                } else {
                    document.graph = graph;
                    auto document_status = document.refresh_content_digest();
                    if (!document_status.ok()) {
                        result.diagnostics.push_back(diagnostics::Diagnostic::error(
                            "OO-APP-ENGINE-DOCUMENT-001", document_status.message()));
                        result.status = api::RunnerStatus::kInvalidRequest;
                        result.stage = api::RunnerStage::kRequestValidation;
                    } else {
                        auto catalog = preparation.build_compile_catalog();
                        if (catalog.is_error()) {
                            result.diagnostics.push_back(diagnostics::Diagnostic::error(
                                "OO-APP-ENGINE-CATALOG-001", catalog.status().message()));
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
                                auto compiled = graph_compiler.compile(*request.blueprint_document,
                                                                       request.compile_options);
                                result.diagnostics.insert(result.diagnostics.end(),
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
                                            diagnostics::Diagnostic::from_status(
                                                root_asset.status()));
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
                                        auto program = preparation.compile_working_project(
                                            program_compiler, compile_root,
                                            project_handle->workspace, request.compile_options,
                                            external_call_targets);
                                        if (!program.ok() || !program.plan.has_value()) {
                                            result.diagnostics.insert(result.diagnostics.end(),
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
                                    result.diagnostics.push_back(diagnostics::Diagnostic::error(
                                        "OO-APP-COMPOSITE-PLAN-001",
                                        "Composite package requires a precompiled execution plan"));
                                    result.status = api::RunnerStatus::kCompileFailed;
                                    language_compile_ok = false;
                                } else {
                                    auto attached = preparation.attach_composite_programs(
                                        *request.precompiled_plan, composites, catalog_value.types,
                                        request.compile_options);
                                    if (!attached.ok()) {
                                        result.diagnostics.push_back(
                                            diagnostics::Diagnostic::from_status(attached));
                                        result.status = api::RunnerStatus::kCompileFailed;
                                        language_compile_ok = false;
                                    }
                                }
                            }
                            if (language_compile_ok && request.precompiled_plan.has_value()) {
                                auto composite_runtime = preparation.prepare_composite_runtime(
                                    run_id, *request.precompiled_plan, artifact_store, pool,
                                    executors, stateful_executors,
                                    run->control->cancellation_token());
                                if (!composite_runtime.ok()) {
                                    result.diagnostics.push_back(
                                        diagnostics::Diagnostic::from_status(composite_runtime));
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
            auto report_status =
                write_report_from_snapshot(options.snapshot_path, options.report_path);
            if (!report_status.ok()) {
                final_status.lifecycle = SessionLifecycle::kFailed;
                final_status.status = api::RunnerStatus::kSnapshotFailed;
                final_status.diagnostics.push_back(diagnostics::Diagnostic::error(
                    "OO-APP-ENGINE-REPORT-001", report_status.message()));
            }
        }

        {
            std::lock_guard<std::mutex> lock(mutex);
            run->status = final_status;

            if (auto session_it = sessions.entries.find(session_id); session_it != sessions.entries.end()) {
                session_it->second.summary.lifecycle = final_status.lifecycle;
                session_it->second.summary.active_run_id.clear();
                session_it->second.summary.last_snapshot_path = final_status.snapshot_path;
            }
        }
        return final_status;
    }

[[nodiscard]] Result<std::shared_ptr<RunRecord>> RunService::begin_run_locked(
        const std::string& session_id, RunOptions& options,
        blueprint::BlueprintDocument& document) {
        auto session_it = sessions.entries.find(session_id);
        if (session_it == sessions.entries.end()) {
            return Result<std::shared_ptr<RunRecord>>::Error(
                app_status(ErrorCode::kInvalidArgument, "session does not exist: " + session_id,
                           "session_id", "Create a session before starting a run."));
        }
        if (running(session_it->second.summary.lifecycle)) {
            return Result<std::shared_ptr<RunRecord>>::Error(
                app_status(ErrorCode::kInvalidArgument, "session already has an active run",
                           "session.lifecycle", "Wait, pause/cancel, or use a different session."));
        }
        if (active_runs >= config.max_concurrent_runs) {
            return Result<std::shared_ptr<RunRecord>>::Error(
                app_status(ErrorCode::kResourceExhausted, "engine concurrent run limit reached",
                           "max_concurrent_runs",
                           "Wait for an active run to finish or raise the engine limit."));
        }

        if (options.run_id.empty()) options.run_id = make_run_id(session_id);
        if (!valid_id(options.run_id)) {
            return Result<std::shared_ptr<RunRecord>>::Error(
                app_status(ErrorCode::kInvalidArgument, "run id is invalid", "run_id",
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
            run->resources = std::make_shared<RunResourceBundle>(config, resources.engine_threads,
                                                                 resources.artifact_budget, resources.worker_budget);
        } catch (const std::exception&) {
            return Result<std::shared_ptr<RunRecord>>::Error(
                app_status(ErrorCode::kResourceExhausted, "unable to allocate run infrastructure",
                           "run.resources", "Reduce concurrent runs or available worker counts."));
        }
        run->control = std::make_shared<runtime::RunControl>();
        run->simulation_control = std::make_shared<simulation::SimulationEventControl>();
        if (options.debug_config.has_value()) {
            options.debug_config->run_id = options.run_id;
            auto controller = debug::DebugController::create(*options.debug_config);
            if (!controller.ok())
                return Result<std::shared_ptr<RunRecord>>::Error(controller.status());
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

RunService::~RunService() {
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


}  // namespace openocean::app::engine
