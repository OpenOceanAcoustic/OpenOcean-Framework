#include "prepare_run.hpp"

#include <chrono>
#include <map>
#include <set>

#include "../../api/runner_request_validation.hpp"
#include "diagnostics.hpp"
#include "document.hpp"
#include "openocean/compiler/execution_plan_validator.hpp"
#include "preparation.hpp"
#include "snapshot.hpp"
namespace openocean::app::engine {
PreparedRunResult PreparedRunFactory::prepare(const EngineConfig& config,
                                              const RunPreparation& preparation,
                                              RunPreparationInput input, const RunOptions& options,
                                              const RunExecutionSinks& sinks) {
    const auto elapsed = [](std::chrono::steady_clock::time_point started) {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                             std::chrono::steady_clock::now() - started)
                                             .count());
    };
    std::map<std::string, std::uint64_t> timings;
    bool compile_cache_hit = false;
    const auto admission_started = std::chrono::steady_clock::now();
    auto document = std::move(input.document);
    const auto run_id = options.run_id;
    auto graph = document.graph;
    auto payloads = runtime_payloads(document);
    const auto project_binding = input.project_binding;
    const auto project_handle = input.project;

    api::RunnerResult result;
    result.stage = api::RunnerStage::kRequestValidation;
    result.status = api::RunnerStatus::kRuntimeFailed;

    auto inspection =
        std::make_shared<plugin::PackageInspectionSession>(config.performance.metadata_cache_bytes);
    std::vector<PreparedComposite> composites;
    auto dir_status = preparation.resolve_composite_nodes(graph, composites, inspection);
    const bool composite_resolved = dir_status.ok();
    if (!dir_status.ok()) {
        result.diagnostics.push_back(
            diagnostics::Diagnostic::error("OO-APP-ENGINE-COMPOSITE-001", dir_status.message()));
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
        auto& artifact_store = input.resources->shared_artifacts;
        auto& pool = input.resources->process_pool;
        runtime::NodeExecutorRegistry executors;
        simulation::StatefulExecutorFactoryRegistry stateful_executors;

        auto socket_diagnostics = preparation.validate_socket_graph(graph, payloads);
        timings["prepare.request_admission"] = elapsed(admission_started);
        if (!socket_diagnostics.empty()) {
            result.diagnostics = std::move(socket_diagnostics);
            result.status = api::RunnerStatus::kInvalidRequest;
            result.stage = api::RunnerStage::kRequestValidation;
        } else {
            const auto worker_started = std::chrono::steady_clock::now();
            auto runtime_status = preparation.prepare_runtime(
                run_id, graph, payloads, artifact_store, pool, executors, stateful_executors,
                input.control->cancellation_token(), inspection);
            timings["prepare.worker_startup"] = elapsed(worker_started);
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
                    const auto dependency_started = std::chrono::steady_clock::now();
                    std::optional<std::unique_lock<std::mutex>> project_lock;
                    auto inspected_graph = preparation.inspect_compile_packages(graph, inspection);
                    if (!inspected_graph.ok()) {
                        result.diagnostics.push_back(
                            diagnostics::Diagnostic::from_status(inspected_graph));
                        result.status = api::RunnerStatus::kInvalidRequest;
                        result.stage = api::RunnerStage::kRequestValidation;
                        result.stage_timings_us = timings;
                        result.stage_timings_us["prepare.dependency_check"] =
                            elapsed(dependency_started);
                        return result;
                    }
                    if (project_binding.has_value() && project_handle) {
                        project_lock.emplace(project_handle->mutex);
                        auto inspected = preparation.inspect_project_packages(
                            project_handle->workspace, project_binding->asset_id, inspection);
                        if (!inspected.ok()) {
                            result.diagnostics.push_back(
                                diagnostics::Diagnostic::from_status(inspected));
                            result.status = api::RunnerStatus::kInvalidRequest;
                            result.stage = api::RunnerStage::kRequestValidation;
                            result.stage_timings_us = timings;
                            result.stage_timings_us["prepare.dependency_check"] =
                                elapsed(dependency_started);
                            return result;
                        }
                    }
                    auto catalog = preparation.build_compile_catalog(inspection);
                    timings["prepare.dependency_check"] = elapsed(dependency_started);
                    if (catalog.is_error()) {
                        result.diagnostics.push_back(diagnostics::Diagnostic::error(
                            "OO-APP-ENGINE-CATALOG-001", catalog.status().message()));
                        result.status = api::RunnerStatus::kInvalidRequest;
                        result.stage = api::RunnerStage::kRequestValidation;
                    } else {
                        const auto& catalog_value = *catalog.value();
                        api::RunnerRequest request;
                        request.blueprint_document = std::move(document);
                        request.compile_options = catalog_value.options;
                        request.compile_options.plan_id_prefix = "app";
                        request.compile_options.cancellation = input.control->cancellation_token();
                        request.compile_options.analysis_deadline =
                            std::chrono::steady_clock::now() +
                            std::chrono::milliseconds(request.compile_options.timeout_ms);
                        request.run_id = run_id;
                        request.workflow_name = options.workflow_name.empty()
                                                    ? "OpenOcean Facade run"
                                                    : options.workflow_name;
                        request.cache_root =
                            options.cache_root.empty() ? config.cache_root : options.cache_root;
                        request.cache_store = input.resources->cache;
                        request.inline_budget = input.resources->inline_budget;
                        request.snapshot_path = options.snapshot_path;
                        request.resume_snapshot_path = options.resume_snapshot_path;
                        if (options.write_trace) {
                            request.trace_config = trace::TraceSessionConfig{};
                            request.trace_config->output_path = options.trace_path;
                        }
                        request.node_executors = &executors;
                        request.stateful_executors = &stateful_executors;
                        request.run_control = input.control;
                        request.debug_controller = input.debug_controller;
                        request.thread_pool = &input.resources->thread_pool;
                        request.resource_manager = &input.resources->temp_resources;
                        request.event_sink = sinks.event;
                        request.simulation_options = options.simulation_options;
                        if (request.blueprint_document->simulation.enabled) {
                            if (!request.simulation_options.has_value()) {
                                request.simulation_options = simulation::SimulationRunOptions{};
                            }
                            request.simulation_options->external_event_control =
                                input.simulation_control;
                            request.simulation_options->status_sink = sinks.simulation;
                        }

                        const auto compile_started = std::chrono::steady_clock::now();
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
                                    auto program = preparation.compile_working_project(
                                        program_compiler, compile_root, project_handle->workspace,
                                        request.compile_options, external_call_targets);
                                    compile_cache_hit = program.cache_hit;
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
                        project_lock.reset();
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
                                run_id, *request.precompiled_plan, artifact_store, pool, executors,
                                stateful_executors, input.control->cancellation_token(),
                                inspection);
                            if (!composite_runtime.ok()) {
                                result.diagnostics.push_back(
                                    diagnostics::Diagnostic::from_status(composite_runtime));
                                result.status = api::RunnerStatus::kInvalidRequest;
                                language_compile_ok = false;
                            }
                        }
                        if (language_compile_ok) {
                            api::Runner runner(catalog_value.types);
                            auto request_diagnostics = api::detail::validate_run_request(request);
                            if (!request_diagnostics.empty()) {
                                result = {};
                                result.stage = api::RunnerStage::kRequestValidation;
                                result.status = api::RunnerStatus::kInvalidRequest;
                                result.snapshot_path = request.snapshot_path;
                                result.diagnostics = std::move(request_diagnostics);
                                timings["prepare.compile_and_plan_freeze"] =
                                    elapsed(compile_started);
                                result.stage_timings_us = timings;
                                return result;
                            }
                            auto compiled = runner.compile(request);
                            timings["prepare.compile_and_plan_freeze"] =
                                elapsed(compile_started);
                            if (!compiled.ok()) {
                                for (const auto& [stage, duration] : timings)
                                    compiled.stage_timings_us[stage] = duration;
                                return compiled;
                            }
                            // Runner::compile appends plan-validation diagnostics. It
                            // will validate the frozen plan again during execution;
                            // retain only graph-compiler diagnostics to avoid duplicates.
                            auto plan_diagnostics =
                                compiler::validate_execution_plan(*compiled.plan);
                            auto compile_diagnostics = std::move(compiled.diagnostics);
                            compile_diagnostics.resize(compile_diagnostics.size() -
                                                       plan_diagnostics.size());
                            request.precompiled_plan = std::move(*compiled.plan);
                            return std::unique_ptr<PreparedRun>(new PreparedRun(
                                std::move(input.resources), std::move(runner), std::move(executors),
                                std::move(stateful_executors), std::move(request),
                                std::move(compile_diagnostics), std::move(timings),
                                compile_cache_hit));
                        }
                    }
                }
            }
        }
    }

    result.stage_timings_us = std::move(timings);
    return result;
}

}  // namespace openocean::app::engine
