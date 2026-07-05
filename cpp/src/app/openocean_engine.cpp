#include "openocean/app/openocean_engine.hpp"

#include "openocean/process/process_pool.hpp"
#include "openocean/process/protocol_worker_runtime.hpp"
#include "openocean/nodes/builtin_nodes.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/resource/atomic_file_writer.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <deque>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <unordered_map>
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
        case runtime::ExecutionEvent::Type::kRunStarted: return "run_started";
        case runtime::ExecutionEvent::Type::kRunCompleted: return "run_completed";
        case runtime::ExecutionEvent::Type::kRunCancelled: return "run_cancelled";
        case runtime::ExecutionEvent::Type::kRunPaused: return "run_paused";
    }
    return "unknown";
}

[[nodiscard]] SessionLifecycle lifecycle_from_result(const api::RunnerResult& result) noexcept {
    if (result.execution.paused > 0U) return SessionLifecycle::kPaused;
    if (result.execution.cancelled > 0U) return SessionLifecycle::kCancelled;
    if (result.ok()) return SessionLifecycle::kCompleted;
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
    auto status = ensure_parent(path, field_path);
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

[[nodiscard]] Result<blueprint::Graph> parse_graph_json(std::string_view graph_json) {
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
}

[[nodiscard]] Result<runtime::RunContext::DataPayload> parse_payload_json(
    std::string_view payload_json) {
    auto parsed = Json::parse(payload_json, nullptr, false);
    if (parsed.is_discarded()) {
        return Result<runtime::RunContext::DataPayload>::Error(app_status(
            ErrorCode::kJsonSyntax,
            "node payload is not valid JSON",
            "payload_json",
            "Send a UTF-8 JSON payload or a stable envelope JSON object."));
    }
    const auto text = parsed.dump();
    return Result<runtime::RunContext::DataPayload>::Ok(
        runtime::RunContext::DataPayload(text.begin(), text.end()));
}

[[nodiscard]] Json payload_to_json(const runtime::RunContext::DataPayload& payload) {
    const auto text = std::string(payload.begin(), payload.end());
    auto parsed = Json::parse(text, nullptr, false);
    return parsed.is_discarded() ? Json::object() : parsed;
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

[[nodiscard]] process::ProcessPoolPolicy process_pool_policy() {
    process::ProcessPoolPolicy policy;
    policy.max_workers = 1;
    policy.lease_timeout = std::chrono::milliseconds{5000};
    policy.idle_ttl = std::chrono::milliseconds{1000};
    policy.max_requests_per_worker = 1;
    policy.reset_after_run = false;
    return policy;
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

struct OpenOceanEngine::Impl {
    struct SessionState {
        SessionSummary summary;
        blueprint::Graph graph;
        std::unordered_map<std::string, runtime::RunContext::DataPayload> payloads_by_node_id;
    };

    struct RunRecord {
        EngineRunStatus status;
        std::shared_ptr<runtime::RunControl> control;
        std::deque<EngineEvent> events;
        std::uint64_t next_sequence = 1;
        std::uint64_t dropped_events = 0;
        std::thread worker;
    };

    explicit Impl(EngineConfig value)
        : config(std::move(value)) {
        if (config.cache_root.empty()) config.cache_root = config.workspace_root / "cache";
        if (config.snapshot_root.empty()) config.snapshot_root = config.workspace_root / "snapshots";
        if (config.report_root.empty()) config.report_root = config.workspace_root / "reports";
        if (config.process_pool_root.empty()) {
            config.process_pool_root = config.workspace_root / "process_pool";
        }
        if (config.max_concurrent_runs == 0U) config.max_concurrent_runs = 1;
        if (config.event_ring_capacity == 0U) config.event_ring_capacity = 1;
    }

    ~Impl() {
        std::vector<std::thread> threads;
        {
            std::lock_guard<std::mutex> lock(mutex);
            for (auto& [_, run] : runs) {
                if (run->control) run->control->request_cancel();
                if (run->worker.joinable()) threads.push_back(std::move(run->worker));
            }
        }
        for (auto& thread : threads) {
            if (thread.joinable()) thread.join();
        }
    }

    EngineConfig config;
    mutable std::mutex mutex;
    std::unordered_map<std::string, SessionState> sessions;
    std::unordered_map<std::string, std::shared_ptr<RunRecord>> runs;
    std::vector<std::shared_ptr<artifact::SharedArtifactStore>> resolver_artifact_stores;
    std::size_t active_runs = 0;

    [[nodiscard]] SessionSummary make_summary(const SessionState& session) const {
        return session.summary;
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
        run->events.push_back(std::move(out));
        run->status.event_count = run->events.size();
        run->status.dropped_event_count = run->dropped_events;
    }

    [[nodiscard]] Status apply_patch_locked(SessionState& session,
                                            const GraphPatch& patch) {
        if (running(session.summary.lifecycle)) {
            return app_status(ErrorCode::kInvalidArgument,
                              "cannot modify graph while the session is running",
                              "session.lifecycle",
                              "Pause, cancel or wait for the active run before editing.");
        }

        for (const auto& op : patch.operations) {
            switch (op.kind) {
                case GraphPatchKind::kAddNode:
                    if (!session.graph.add_node(op.node)) {
                        return app_status(ErrorCode::kInvalidArgument,
                                          "failed to add node",
                                          "patch.operations.node",
                                          "Use a non-empty unique node id.");
                    }
                    break;
                case GraphPatchKind::kUpdateNode: {
                    auto* node = session.graph.find_node(op.node.id);
                    if (node == nullptr) {
                        return app_status(ErrorCode::kPluginNotFound,
                                          "node does not exist: " + op.node.id,
                                          "patch.operations.node.id",
                                          "Add the node before updating it.");
                    }
                    *node = op.node;
                    break;
                }
                case GraphPatchKind::kRemoveNode:
                    if (!session.graph.remove_node(op.node_id)) {
                        return app_status(ErrorCode::kPluginNotFound,
                                          "node does not exist: " + op.node_id,
                                          "patch.operations.node_id",
                                          "Remove only existing nodes.");
                    }
                    session.payloads_by_node_id.erase(op.node_id);
                    break;
                case GraphPatchKind::kAddEdge:
                    if (!session.graph.add_edge(op.edge)) {
                        return app_status(ErrorCode::kInvalidArgument,
                                          "failed to add edge",
                                          "patch.operations.edge",
                                          "Use a non-empty unique edge id.");
                    }
                    break;
                case GraphPatchKind::kRemoveEdge:
                    if (!session.graph.remove_edge(op.edge_id)) {
                        return app_status(ErrorCode::kPluginNotFound,
                                          "edge does not exist: " + op.edge_id,
                                          "patch.operations.edge_id",
                                          "Remove only existing edges.");
                    }
                    break;
                case GraphPatchKind::kSetNodePayloadJson: {
                    if (session.graph.find_node(op.node_id) == nullptr) {
                        return app_status(ErrorCode::kPluginNotFound,
                                          "node does not exist: " + op.node_id,
                                          "patch.operations.node_id",
                                          "Set payload only on an existing node.");
                    }
                    auto payload = parse_payload_json(op.payload_json);
                    if (payload.is_error()) return payload.status();
                    session.payloads_by_node_id[op.node_id] = std::move(payload).value();
                    break;
                }
                case GraphPatchKind::kSetEdgeFieldBindings: {
                    auto* edge = const_cast<blueprint::Edge*>(session.graph.find_edge(op.edge_id));
                    if (edge == nullptr) {
                        return app_status(ErrorCode::kPluginNotFound,
                                          "edge does not exist: " + op.edge_id,
                                          "patch.operations.edge_id",
                                          "Set bindings only on an existing edge.");
                    }
                    edge->field_bindings = op.field_bindings;
                    break;
                }
                case GraphPatchKind::kSetGraphMetadata:
                    session.graph.metadata = op.metadata;
                    break;
            }
        }
        ++session.summary.graph_revision;
        session.summary.graph_id = session.graph.id;
        return Status::Ok();
    }

    [[nodiscard]] Status prepare_runtime(const std::string& run_id,
                                         blueprint::Graph& graph,
                                         const std::unordered_map<std::string, runtime::RunContext::DataPayload>& payloads,
                                         artifact::SharedArtifactStore& artifact_store,
                                         process::ProcessPoolManager& pool,
                                         runtime::NodeExecutorRegistry& executors) const {
        nodes::BuiltinRuntimeOptions builtin_options;
        builtin_options.allow_output_overwrite = false;
        builtin_options.max_payload_bytes = 64U * 1024U * 1024U;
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
                } else if (sink_path.is_relative()) {
                    sink_path = artifact_root / sink_path;
                }
                builtin_options.save_paths.emplace(node.id, std::move(sink_path));
            }
        }
        auto builtin_install = nodes::install_builtin_node_executors(executors, std::move(builtin_options));
        if (!builtin_install.ok()) return builtin_install;

        process::ProtocolWorkerRuntimeOptions runtime_options;
        runtime_options.pool_manager = &pool;
        runtime_options.require_cache_identity = true;

        std::set<std::pair<std::string, std::string>> resolved_plugins;
        for (const auto& node : graph.nodes) {
            if (node.plugin_id.empty()) continue;
            if (node.plugin_id == "openocean.builtin") continue;

            plugin::RuntimeResolveOptions options;
            options.plugin_store_root = config.plugin_store_root;
            options.plugin_id = node.plugin_id;
            options.plugin_version = node.plugin_version;
            options.process_root = config.process_pool_root / run_id;
            options.shared_artifacts = &artifact_store;

            auto resolved = plugin::resolve_process_worker_runtime(options);
            if (resolved.is_error()) return resolved.status();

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
            resolved_plugins.emplace(node.plugin_id, node.plugin_version);
        }

        for (const auto& [node_id, payload] : payloads) {
            runtime_options.default_inputs_by_node_id.emplace(node_id, payload);
        }

        auto install = process::install_protocol_worker_node_executor(
            executors,
            std::move(runtime_options));
        if (!install.ok()) return install;

        (void)resolved_plugins;
        return Status::Ok();
    }

    [[nodiscard]] EngineRunStatus execute_run(const std::string& session_id,
                                              std::shared_ptr<RunRecord> run,
                                              blueprint::Graph graph,
                                              std::unordered_map<std::string, runtime::RunContext::DataPayload> payloads,
                                              RunOptions options) {
        const auto run_id = options.run_id;
        {
            std::lock_guard<std::mutex> lock(mutex);
            run->status.lifecycle = SessionLifecycle::kRunning;
        }

        api::RunnerResult result;
        result.stage = api::RunnerStage::kRequestValidation;
        result.status = api::RunnerStatus::kRuntimeFailed;

        auto dir_status = ensure_directory(config.cache_root, "cache_root");
        if (dir_status.ok()) dir_status = ensure_directory(config.snapshot_root, "snapshot_root");
        if (dir_status.ok()) dir_status = ensure_directory(config.report_root, "report_root");
        if (dir_status.ok()) dir_status = ensure_directory(config.process_pool_root, "process_pool_root");
        if (!dir_status.ok()) {
            result.diagnostics.push_back(diagnostics::Diagnostic::error(
                "OO-APP-ENGINE-DIR-001",
                dir_status.message()));
            result.status = api::RunnerStatus::kInvalidRequest;
        } else {
            artifact::SharedArtifactBudget budget;
            budget.max_total_bytes = config.shared_artifact_budget_bytes;
            budget.max_run_bytes = config.shared_artifact_budget_bytes;
            budget.max_node_bytes = config.shared_artifact_budget_bytes;
            artifact::SharedArtifactStore artifact_store(budget, 1);
            process::ProcessPoolManager pool(process_pool_policy());
            runtime::NodeExecutorRegistry executors;

            auto runtime_status = prepare_runtime(run_id,
                                                  graph,
                                                  payloads,
                                                  artifact_store,
                                                  pool,
                                                  executors);
            if (!runtime_status.ok()) {
                result.diagnostics.push_back(diagnostics::Diagnostic::error(
                    "OO-APP-ENGINE-RUNTIME-001",
                    runtime_status.message()));
                result.status = api::RunnerStatus::kInvalidRequest;
            } else {
                api::RunnerRequest request;
                request.graph = std::move(graph);
                request.compile_options = plugin::relaxed_runtime_compile_options("app");
                request.run_id = run_id;
                request.workflow_name = options.workflow_name.empty()
                    ? "OpenOcean Facade run"
                    : options.workflow_name;
                request.cache_root = options.cache_root.empty()
                    ? config.cache_root / run_id
                    : options.cache_root;
                request.snapshot_path = options.snapshot_path;
                request.resume_snapshot_path = options.resume_snapshot_path;
                request.node_executors = &executors;
                request.run_control = run->control;
                request.event_sink = [this, run](const runtime::ExecutionEvent& event) {
                    std::lock_guard<std::mutex> lock(mutex);
                    append_event_locked(run, event);
                };

                api::Runner runner;
                result = runner.run(request);
            }

            pool.shutdown();
            artifact_store.shutdown();
        }

        const auto lifecycle = lifecycle_from_result(result);
        EngineRunStatus final_status;
        final_status.session_id = session_id;
        final_status.run_id = run_id;
        final_status.lifecycle = lifecycle;
        final_status.stage = result.stage;
        final_status.status = result.status;
        final_status.execution = result.execution;
        final_status.snapshot_path = options.snapshot_path;
        final_status.report_path = options.report_path;
        final_status.diagnostics = result.diagnostics;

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
            final_status.event_count = run->events.size();
            final_status.dropped_event_count = run->dropped_events;
            run->status = final_status;

            if (auto session_it = sessions.find(session_id); session_it != sessions.end()) {
                session_it->second.summary.lifecycle = final_status.lifecycle;
                session_it->second.summary.active_run_id.clear();
                session_it->second.summary.last_snapshot_path = final_status.snapshot_path;
            }
            if (active_runs > 0U) --active_runs;
        }
        return final_status;
    }

    [[nodiscard]] Result<std::shared_ptr<RunRecord>> begin_run_locked(
        const std::string& session_id,
        RunOptions& options,
        blueprint::Graph& graph,
        std::unordered_map<std::string, runtime::RunContext::DataPayload>& payloads) {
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

        auto run = std::make_shared<RunRecord>();
        run->control = std::make_shared<runtime::RunControl>();
        run->status.session_id = session_id;
        run->status.run_id = options.run_id;
        run->status.lifecycle = SessionLifecycle::kRunning;
        run->status.snapshot_path = options.snapshot_path;
        run->status.report_path = options.report_path;

        graph = session_it->second.graph;
        payloads = session_it->second.payloads_by_node_id;
        session_it->second.summary.lifecycle = SessionLifecycle::kRunning;
        session_it->second.summary.active_run_id = options.run_id;
        runs[options.run_id] = run;
        ++active_runs;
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
    session.graph = std::move(initial_graph);
    session.summary.session_id = session_id;
    session.summary.graph_id = session.graph.id;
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
    if (running(it->second.summary.lifecycle)) {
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
    if (running(it->second.summary.lifecycle)) {
        return app_status(ErrorCode::kInvalidArgument,
                          "cannot modify graph while the session is running",
                          "session.lifecycle",
                          "Pause, cancel or wait for the active run before editing.");
    }
    it->second.graph = std::move(graph).value();
    it->second.summary.graph_id = it->second.graph.id;
    ++it->second.summary.graph_revision;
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
    return Result<std::string>::Ok(it->second.graph.to_json());
}

Status OpenOceanEngine::apply_graph_patch(const std::string& session_id,
                                          const GraphPatch& patch) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->sessions.find(session_id);
    if (it == impl_->sessions.end()) {
        return app_status(ErrorCode::kInvalidArgument,
                          "session does not exist: " + session_id,
                          "session_id",
                          "Create a session before patching its graph.");
    }
    return impl_->apply_patch_locked(it->second, patch);
}

api::RunnerResult OpenOceanEngine::validate_graph(const std::string& session_id) const {
    blueprint::Graph graph;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto it = impl_->sessions.find(session_id);
        if (it == impl_->sessions.end()) {
            return invalid_runner_result("session does not exist: " + session_id, "session_id");
        }
        graph = it->second.graph;
    }

    api::RunnerRequest request;
    request.graph = std::move(graph);
    request.compile_options = plugin::relaxed_runtime_compile_options("app-validate");
    api::Runner runner;
    return runner.compile(request);
}

Result<plugin::InstalledPluginPackage> OpenOceanEngine::install_plugin(
    const fs::path& apkg_root) {
    plugin::PluginInstallOptions options;
    options.plugin_store_root = impl_->config.plugin_store_root;
    return plugin::install_apkg_package(apkg_root, options);
}

Result<std::vector<plugin::PluginStoreEntry>> OpenOceanEngine::list_plugins() const {
    return plugin::list_installed_plugins(impl_->config.plugin_store_root);
}

Result<plugin::ApkgPackage> OpenOceanEngine::inspect_plugin(const fs::path& apkg_root) const {
    return plugin::inspect_apkg_package(apkg_root);
}

Result<plugin::ResolvedPluginRuntime> OpenOceanEngine::resolve_plugin_runtime(
    const std::string& plugin_id,
    const std::string& plugin_version) {
    artifact::SharedArtifactBudget budget;
    budget.max_total_bytes = impl_->config.shared_artifact_budget_bytes;
    budget.max_run_bytes = impl_->config.shared_artifact_budget_bytes;
    budget.max_node_bytes = impl_->config.shared_artifact_budget_bytes;
    auto store = std::make_shared<artifact::SharedArtifactStore>(budget, 1);

    plugin::RuntimeResolveOptions options;
    options.plugin_store_root = impl_->config.plugin_store_root;
    options.plugin_id = plugin_id;
    options.plugin_version = plugin_version;
    options.process_root = impl_->config.process_pool_root / ".resolve";
    options.shared_artifacts = store.get();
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
    return Result<InstalledSample>::Ok(std::move(sample));
}

Result<RunHandle> OpenOceanEngine::start_run(const std::string& session_id,
                                             RunOptions options) {
    blueprint::Graph graph;
    std::unordered_map<std::string, runtime::RunContext::DataPayload> payloads;
    std::shared_ptr<Impl::RunRecord> run;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        auto begin = impl_->begin_run_locked(session_id, options, graph, payloads);
        if (begin.is_error()) return Result<RunHandle>::Error(begin.status());
        run = std::move(begin).value();
    }

    const auto run_id = options.run_id;
    run->worker = std::thread([this,
                               session_id,
                               run,
                               graph = std::move(graph),
                               payloads = std::move(payloads),
                               options = std::move(options)]() mutable {
        (void)impl_->execute_run(session_id, run, std::move(graph), std::move(payloads),
                                 std::move(options));
    });
    return Result<RunHandle>::Ok(RunHandle{session_id, run_id});
}

Result<EngineRunStatus> OpenOceanEngine::run_blocking(const std::string& session_id,
                                                      RunOptions options) {
    blueprint::Graph graph;
    std::unordered_map<std::string, runtime::RunContext::DataPayload> payloads;
    std::shared_ptr<Impl::RunRecord> run;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        auto begin = impl_->begin_run_locked(session_id, options, graph, payloads);
        if (begin.is_error()) return Result<EngineRunStatus>::Error(begin.status());
        run = std::move(begin).value();
    }
    auto status = impl_->execute_run(session_id, run, std::move(graph), std::move(payloads),
                                     std::move(options));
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
    it->second->control->request_cancel();
    it->second->status.lifecycle = SessionLifecycle::kCancelled;
    return Status::Ok();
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

Status OpenOceanEngine::build_report(const fs::path& snapshot_path,
                                     const fs::path& report_path) const {
    return write_report_from_snapshot(snapshot_path, report_path);
}

}  // namespace openocean::app
