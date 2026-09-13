#include "plugins.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <shared_mutex>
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
#include "openocean/resource/scope_guard.hpp"
#include "projects.hpp"
#include "resources.hpp"
#include "snapshot.hpp"
#include "templates.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<plugin::InstalledPluginPackage> PluginService::install_plugin(
    const fs::path& apkg_root, plugin::PluginInstallMode mode) {
    auto reserved = execution.begin_maintenance();
    if (!reserved.ok()) return Result<plugin::InstalledPluginPackage>::Error(reserved);
    resource::ScopeGuard release([this]() noexcept { execution.end_maintenance(); });
    std::unique_lock store_access(*execution.resources.plugin_store_gate);
    plugin::PluginInstallOptions options;
    options.plugin_store_root = config.plugin_store_root;
    options.mode = mode;
    return plugin::install_apkg_package(apkg_root, options);
}

Result<plugin::RemovedPluginPackage> PluginService::uninstall_plugin(
    const std::string& plugin_id, const std::string& plugin_version) {
    auto reserved = execution.begin_maintenance();
    if (!reserved.ok()) return Result<plugin::RemovedPluginPackage>::Error(reserved);
    resource::ScopeGuard release([this]() noexcept { execution.end_maintenance(); });
    std::unique_lock store_access(*execution.resources.plugin_store_gate);
    plugin::PluginInstallOptions options;
    options.plugin_store_root = config.plugin_store_root;
    return plugin::uninstall_apkg_package(plugin_id, plugin_version, options);
}

Result<std::vector<plugin::PluginStoreEntry>> PluginService::list_plugins() const {
    std::shared_lock store_read(*execution.resources.plugin_store_gate);
    return plugin::list_installed_plugins(config.plugin_store_root);
}

Result<plugin::ApkgPackage> PluginService::inspect_plugin(const fs::path& apkg_root) const {
    return plugin::inspect_apkg_package(apkg_root);
}

Result<CompositePackageInspection> PluginService::inspect_composite_package(
    const std::string& plugin_id, const std::string& plugin_version) const {
    std::shared_lock store_read(*execution.resources.plugin_store_gate);
    return detail::CompositePackageService(config).inspect(plugin_id, plugin_version);
}

Result<CompositeDependencyGraph> PluginService::resolve_package_dependency_graph(
    const std::string& plugin_id, const std::string& plugin_version) const {
    std::shared_lock store_read(*execution.resources.plugin_store_gate);
    return detail::CompositePackageService(config).dependency_graph(plugin_id, plugin_version);
}

Result<CompositeDerivationResult> PluginService::derive_composite_to_project(
    DeriveCompositeRequest request) {
    auto reserved = execution.begin_maintenance();
    if (!reserved.ok()) return Result<CompositeDerivationResult>::Error(reserved);
    resource::ScopeGuard release([this]() noexcept { execution.end_maintenance(); });
    std::shared_lock store_access(*execution.resources.plugin_store_gate);

    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (execution.admitted_runs != 0U) {
            return Result<CompositeDerivationResult>::Error(app_status(
                ErrorCode::kRuntimeError, "composite derivation is blocked while runs are active",
                "engine.active_runs", "Wait for active runs to finish."));
        }
        const auto found = projects.entries.find(request.project_id);
        if (found == projects.entries.end()) {
            return Result<CompositeDerivationResult>::Error(
                app_status(ErrorCode::kInvalidArgument, "project is not open", "project_id",
                           "Open the target project before deriving a package."));
        }
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    auto result =
        detail::CompositePackageService(config).derive(handle->workspace, std::move(request));
    if (result.ok()) {
        projects.maybe_autosave_locked(*handle, result.value().transaction.affected_assets);
    }
    return result;
}

Result<CompositeBuildResult> PluginService::build_composite_package(BuildCompositeRequest request) {
    auto reserved = execution.begin_maintenance();
    if (!reserved.ok()) return Result<CompositeBuildResult>::Error(reserved);
    resource::ScopeGuard release([this]() noexcept { execution.end_maintenance(); });
    std::shared_lock store_access(*execution.resources.plugin_store_gate);

    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (execution.admitted_runs != 0U) {
            return Result<CompositeBuildResult>::Error(app_status(
                ErrorCode::kRuntimeError, "composite build is blocked while runs are active",
                "engine.active_runs", "Wait for active runs to finish."));
        }
        const auto found = projects.entries.find(request.project_id);
        if (found == projects.entries.end()) {
            return Result<CompositeBuildResult>::Error(
                app_status(ErrorCode::kInvalidArgument, "project is not open", "project_id",
                           "Open the derived project before building."));
        }
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return detail::CompositePackageService(config).build(handle->workspace, std::move(request));
}

plugin::ApkgValidationReport PluginService::validate_composite_package(
    const fs::path& package_path, plugin::ApkgValidationProfile profile) const {
    return detail::CompositePackageService(config).validate(package_path, profile);
}

Result<plugin::ResolvedPluginRuntime> PluginService::resolve_plugin_runtime(
    const std::string& plugin_id, const std::string& plugin_version) {
    std::shared_lock store_read(*execution.resources.plugin_store_gate);
    artifact::SharedArtifactBudget budget;
    budget.max_total_bytes = config.shared_artifact_budget_bytes;
    budget.max_run_bytes = config.shared_artifact_budget_bytes;
    budget.max_node_bytes = config.shared_artifact_budget_bytes;
    auto store = std::make_shared<artifact::SharedArtifactStore>(
        budget, 1, execution.resources.artifact_budget);

    plugin::RuntimeResolveOptions options;
    options.plugin_store_root = config.plugin_store_root;
    options.plugin_id = plugin_id;
    options.plugin_version = plugin_version;
    options.process_root = config.process_pool_root / ".resolve";
    options.shared_artifacts = store.get();
    if (!config.export_root.empty()) {
        options.environment["OPENOCEAN_EXPORT_ROOT"] = config.export_root.string();
    }
    auto resolved = plugin::resolve_process_worker_runtime(options);
    if (resolved.is_error()) return resolved;

    std::lock_guard<std::mutex> lock(mutex);
    execution.resolver_artifact_stores.push_back(std::move(store));
    return resolved;
}

Result<InstalledSample> PluginService::load_installed_sample(
    const std::string& plugin_id, const std::string& plugin_version) const {
    std::shared_lock store_read(*execution.resources.plugin_store_gate);
    auto graph =
        plugin::load_installed_sample_graph(config.plugin_store_root, plugin_id, plugin_version);
    if (graph.is_error()) {
        return Result<InstalledSample>::Error(graph.status());
    }
    auto payload =
        plugin::load_installed_sample_payload(config.plugin_store_root, plugin_id, plugin_version);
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
        return Result<InstalledSample>::Error(
            app_status(ErrorCode::kJsonSyntax, "installed sample payload is not valid JSON",
                       "sample.payload_json", "Rebuild the package with a valid sample payload."));
    }
    document.value().node_payloads[sample.sample_node_id] = payload_json;
    auto digest_status = document.value().refresh_content_digest();
    if (!digest_status.ok()) return Result<InstalledSample>::Error(std::move(digest_status));
    sample.blueprint_document_json = document.value().to_json();
    return Result<InstalledSample>::Ok(std::move(sample));
}
}  // namespace openocean::app::engine
