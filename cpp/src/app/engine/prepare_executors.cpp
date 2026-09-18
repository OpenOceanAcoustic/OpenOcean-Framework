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
#include "execution.hpp"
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
#include "plugins.hpp"
#include "preparation.hpp"
#include "resources.hpp"
#include "snapshot.hpp"
#include "templates.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] Status RunPreparation::prepare_runtime(
    const std::string& run_id, blueprint::Graph& graph,
    const std::unordered_map<std::string, runtime::RunContext::DataPayload>& payloads,
    artifact::SharedArtifactStore& artifact_store, process::ProcessPoolManager& pool,
    runtime::NodeExecutorRegistry& executors,
    simulation::StatefulExecutorFactoryRegistry& stateful_executors,
    const concurrency::CancellationToken& run_cancellation,
    const std::shared_ptr<plugin::PackageInspectionSession>& inspection) const {
    std::shared_lock store_read(*store_gate);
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
                auto decoded = payload_to_json(it->second);
                if (!decoded.ok()) return decoded.status();
                const auto& payload = decoded.value();
                if (payload.is_object() && payload.contains("path") &&
                    payload["path"].is_string()) {
                    sink_path = payload["path"].get<std::string>();
                }
            }
            if (sink_path.empty()) {
                const auto extension =
                    node.manifest_node_id == "Builtin.Sink.PlotPreview" ? ".preview.json" : ".json";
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
    python::PythonWorkerOptions python_options;
    python_options.worker_budget = worker_budget;
    python_options.budget_owner = pool.budget_owner();

    std::set<std::pair<std::string, std::string>> resolved_plugins;
    std::set<runtime::ExecutorKey> stateful_manifests;
    for (const auto& node : graph.nodes) {
        if (node.plugin_id.empty()) continue;
        if (node.plugin_id == "openocean.builtin" || node.plugin_id == "openocean.flow" ||
            node.plugin_id == "openocean.language") {
            continue;
        }

        plugin::RuntimeResolveOptions options;
        options.inspection = inspection;
        options.plugin_store_root = config.plugin_store_root;
        options.plugin_id = node.plugin_id;
        options.plugin_version = node.plugin_version;
        options.process_root = config.process_pool_root / run_id;
        options.shared_artifacts = &artifact_store;
        options.allowed_artifact_roots = {config.workspace_root / "artifacts"};
        if (!config.export_root.empty()) {
            options.environment["OPENOCEAN_EXPORT_ROOT"] = config.export_root.string();
        }

        auto execution_kind = plugin::resolve_package_execution_kind(options);
        const bool generic_cli =
            execution_kind.ok() &&
            execution_kind.value() == plugin::PackageExecutionKind::kGenericCli;
        if (execution_kind.is_error() &&
            execution_kind.status().code() != ErrorCode::kFieldMissing) {
            return execution_kind.status();
        }
        if (execution_kind.ok() &&
            execution_kind.value() == plugin::PackageExecutionKind::kBlueprintProgram) {
            continue;
        }
        if (execution_kind.ok() &&
            execution_kind.value() == plugin::PackageExecutionKind::kPythonWorker) {
            if (node.execution.mode != simulation::NodeExecutionMode::kBatch) {
                return app_status(
                    ErrorCode::kPluginVersionMismatch,
                    "packaged Python workers support only batch execution", "node.execution.mode",
                    "Use batch nodes or a protocol worker with scheduled execution support.");
            }
            options.process_root = config.workspace_root / "artifacts" / run_id / "python-workers";
            auto resolved = plugin::resolve_python_worker_runtime(options, node.manifest_node_id);
            if (!resolved.ok()) return resolved.status();
            const auto patched =
                plugin::patch_graph_node_for_python_runtime(graph, resolved.value(), node.id);
            if (!patched.ok()) return patched;
            const auto key = runtime::ExecutorKey::qualified(node.plugin_id, node.plugin_version,
                                                             node.manifest_node_id);
            python_options.specs_by_executor_key.emplace(key, resolved.value().spec);
            continue;
        }
        if (generic_cli) {
            auto resolved = plugin::resolve_command_runtime(options, node.manifest_node_id);
            if (resolved.is_error()) return resolved.status();
            if (node.execution.mode != simulation::NodeExecutionMode::kBatch) {
                return app_status(
                    ErrorCode::kPluginVersionMismatch,
                    "generic CLI plugins only support batch execution", "node.execution.mode",
                    "Use a native process worker for scheduled or stateful execution.");
            }
            auto patch = plugin::patch_graph_node_for_command_runtime(
                graph, resolved.value().package.manifest, resolved.value(), node.id);
            if (!patch.ok()) return patch;
            command_options.default_manifest_node_id = resolved.value().manifest_node_id;
            command_options.specs_by_manifest_node_id.emplace(resolved.value().manifest_node_id,
                                                              resolved.value().spec);
            command_options.specs_by_node_id.emplace(node.id, resolved.value().spec);
            has_command_runtime = true;
            resolved_plugins.emplace(node.plugin_id, node.plugin_version);
            continue;
        }

        auto resolved = plugin::resolve_process_worker_runtime(options, node.manifest_node_id);
        if (resolved.is_error()) return resolved.status();
        if (node.execution.mode != simulation::NodeExecutionMode::kBatch &&
            resolved.value().spec.worker.protocol_version != process::kProcessWorkerProtocolV4) {
            return app_status(
                ErrorCode::kPluginVersionMismatch,
                "scheduled process plugin requires openocean.process_worker.v4",
                "node.execution.mode",
                "Use v1-v3 plugins only as batch nodes or publish a v4 stateful worker.");
        }

        auto patch = plugin::patch_graph_node_for_runtime(graph, resolved.value().package.manifest,
                                                          resolved.value().spec, node.id);
        if (!patch.ok()) return patch;

        runtime_options.default_manifest_node_id = resolved.value().spec.pool_key.manifest_node_id;
        runtime_options.specs_by_manifest_node_id.emplace(
            resolved.value().spec.pool_key.manifest_node_id, resolved.value().spec);
        runtime_options.specs_by_node_id.emplace(node.id, resolved.value().spec);
        if (resolved.value().spec.worker.protocol_version == process::kProcessWorkerProtocolV4 &&
            stateful_manifests
                .insert(runtime::ExecutorKey::qualified(node.plugin_id, node.plugin_version,
                                                        node.manifest_node_id))
                .second) {
            auto stateful_status = process::install_protocol_worker_stateful_executor(
                stateful_executors, resolved.value().spec, pool, run_id, run_cancellation);
            if (!stateful_status.ok()) return stateful_status;
        }
        resolved_plugins.emplace(node.plugin_id, node.plugin_version);
    }

    for (const auto& [node_id, payload] : payloads) {
        runtime_options.default_inputs_by_node_id.emplace(node_id, payload);
        command_options.default_inputs_by_node_id.emplace(node_id, payload);
        python_options.default_inputs_by_node_id.emplace(node_id, payload);
    }

    auto install =
        process::install_protocol_worker_node_executor(executors, std::move(runtime_options));
    if (!install.ok()) return install;
    if (has_command_runtime) {
        auto command_install =
            command::install_command_node_executor(executors, std::move(command_options));
        if (!command_install.ok()) return command_install;
    }

    if (!python_options.specs_by_executor_key.empty()) {
        auto installed =
            python::install_python_worker_node_executor(executors, std::move(python_options));
        if (!installed.ok()) return installed;
    }

    (void)resolved_plugins;
    return Status::Ok();
}

[[nodiscard]] Status RunPreparation::prepare_composite_runtime(
    const std::string& run_id, compiler::ExecutionPlan& plan,
    artifact::SharedArtifactStore& artifact_store, process::ProcessPoolManager& pool,
    runtime::NodeExecutorRegistry& executors,
    simulation::StatefulExecutorFactoryRegistry& stateful_executors,
    const concurrency::CancellationToken& run_cancellation,
    const std::shared_ptr<plugin::PackageInspectionSession>& inspection) const {
    std::shared_lock store_read(*store_gate);
    process::ProtocolWorkerRuntimeOptions process_options;
    process_options.pool_manager = &pool;
    process_options.require_cache_identity = true;
    command::CommandRuntimeOptions command_options;
    command_options.require_cache_identity = true;
    command_options.worker_budget = worker_budget;
    command_options.budget_owner = pool.budget_owner();
    python::PythonWorkerOptions python_options;
    python_options.worker_budget = worker_budget;
    python_options.budget_owner = pool.budget_owner();
    std::set<runtime::ExecutorKey> stateful_executor_keys;

    for (auto& callable : plan.language.callables) {
        for (auto& node : callable.nodes) {
            if (node.plugin_id.empty() || node.plugin_id == "openocean.builtin" ||
                node.plugin_id == "openocean.flow" || node.plugin_id == "openocean.language" ||
                node.language.kind == blueprint::LanguageNodeKind::kCall ||
                node.language.kind == blueprint::LanguageNodeKind::kInterfaceCall) {
                continue;
            }

            plugin::RuntimeResolveOptions options;
            options.inspection = inspection;
            options.plugin_store_root = config.plugin_store_root;
            options.plugin_id = node.plugin_id;
            options.plugin_version = node.plugin_version;
            options.process_root = config.process_pool_root / run_id;
            options.shared_artifacts = &artifact_store;
            options.allowed_artifact_roots = {config.workspace_root / "artifacts"};
            if (!config.export_root.empty()) {
                options.environment["OPENOCEAN_EXPORT_ROOT"] = config.export_root.string();
            }

            auto execution_kind = plugin::resolve_package_execution_kind(options);
            if (execution_kind.is_error()) return execution_kind.status();
            if (execution_kind.value() == plugin::PackageExecutionKind::kBlueprintProgram) {
                return app_status(
                    ErrorCode::kCacheCorrupt,
                    "nested composite node was not compiled into a CallFrame",
                    "language.callables[].nodes",
                    "Rebuild the composite package against its exact dependency lock.");
            }

            if (execution_kind.value() == plugin::PackageExecutionKind::kPythonWorker) {
                if (node.execution.mode != simulation::NodeExecutionMode::kBatch) {
                    return app_status(ErrorCode::kPluginVersionMismatch,
                                      "nested Python workers support only batch execution",
                                      "language.callables[].nodes[].execution.mode",
                                      "Use batch execution for packaged Python plugins.");
                }
                options.process_root =
                    config.workspace_root / "artifacts" / run_id / "python-workers";
                auto resolved =
                    plugin::resolve_python_worker_runtime(options, node.manifest_node_id);
                if (!resolved.ok()) return resolved.status();
                const auto patched =
                    plugin::patch_plan_node_for_python_runtime(node, resolved.value());
                if (!patched.ok()) return patched;
                const auto key = runtime::node_executor_key(node);
                // Root and nested instances of the same exact package share an immutable
                // executor spec; frame-local inputs/configuration remain in RunContext.
                if (!executors.find_executor(key))
                    python_options.specs_by_executor_key.emplace(key, resolved.value().spec);
                continue;
            }
            if (execution_kind.value() == plugin::PackageExecutionKind::kGenericCli) {
                auto resolved = plugin::resolve_command_runtime(options, node.manifest_node_id);
                if (resolved.is_error()) return resolved.status();
                auto patched = plugin::patch_plan_node_for_command_runtime(
                    node, resolved.value().package.manifest, resolved.value());
                if (!patched.ok()) return patched;
                const auto key = runtime::node_executor_key(node);
                command_options.default_manifest_node_id = node.manifest_node_id;
                command_options.specs_by_executor_key.emplace(key, resolved.value().spec);
                continue;
            }

            auto resolved = plugin::resolve_process_worker_runtime(options, node.manifest_node_id);
            if (resolved.is_error()) return resolved.status();
            auto patched = plugin::patch_plan_node_for_runtime(
                node, resolved.value().package.manifest, resolved.value().spec);
            if (!patched.ok()) return patched;
            const auto key = runtime::node_executor_key(node);
            process_options.default_manifest_node_id = node.manifest_node_id;
            process_options.specs_by_executor_key.emplace(key, resolved.value().spec);
            if (node.execution.mode != simulation::NodeExecutionMode::kBatch) {
                if (resolved.value().spec.worker.protocol_version !=
                    process::kProcessWorkerProtocolV4) {
                    return app_status(ErrorCode::kPluginVersionMismatch,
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
        auto status =
            process::install_protocol_worker_node_executor(executors, std::move(process_options));
        if (!status.ok()) return status;
    }
    if (!python_options.specs_by_executor_key.empty()) {
        auto status =
            python::install_python_worker_node_executor(executors, std::move(python_options));
        if (!status.ok()) return status;
    }
    if (!command_options.specs_by_executor_key.empty()) {
        auto status = command::install_command_node_executor(executors, std::move(command_options));
        if (!status.ok()) return status;
    }
    return Status::Ok();
}

}  // namespace openocean::app::engine
