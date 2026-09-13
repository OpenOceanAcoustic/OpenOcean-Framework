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
#include "sessions.hpp"
#include "projects.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Status ProjectService::save_project_checkpoint(const std::string& project_id) {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end())
            return app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                              "Open the project before saving checkpoints.");
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return handle->workspace.save_checkpoint();
}

Result<project::RecoveryCandidate> ProjectService::autosave_blueprint_asset(
    const std::string& project_id, const project::AssetId& asset_id) {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end())
            return Result<project::RecoveryCandidate>::Error(
                app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                           "Open the project before autosave."));
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return handle->workspace.autosave(asset_id);
}

Result<std::vector<project::RecoveryCandidate>> ProjectService::project_recovery_candidates(
    const std::string& project_id) const {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end())
            return Result<std::vector<project::RecoveryCandidate>>::Error(
                app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                           "Open the project before listing recovery candidates."));
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return handle->workspace.recovery_candidates();
}

Result<project::TransactionResult> ProjectService::recover_blueprint_asset(
    const std::string& project_id, const project::AssetId& candidate_id, std::string author) {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end())
            return Result<project::TransactionResult>::Error(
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
        maybe_autosave_locked(*handle, output.affected_assets);
        for (const auto& asset_id : output.affected_assets) {
            auto asset = handle->workspace.load_working_asset(asset_id);
            if (asset.ok()) refreshed.emplace(asset_id, std::move(asset).value().document);
        }
    }
    std::lock_guard<std::mutex> lock(mutex);
    for (auto& [unused, session] : sessions.entries) {
        (void)unused;
        if (!session.project_binding.has_value() ||
            session.project_binding->project_id != project_id)
            continue;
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

Status ProjectService::discard_project_recovery_candidate(const std::string& project_id,
                                                           const project::AssetId& candidate_id) {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end())
            return app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                              "Open the project before discarding recovery data.");
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return handle->workspace.discard_recovery_candidate(candidate_id);
}

Result<std::size_t> ProjectService::empty_project_trash(const std::string& project_id) {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end())
            return Result<std::size_t>::Error(
                app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                           "Open the project before emptying its trash."));
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return handle->workspace.empty_trash();
}

Result<project::BlueprintDiff> ProjectService::diff_blueprint_assets(
    const std::string& project_id, const project::AssetId& before,
    const project::AssetId& after) const {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end())
            return Result<project::BlueprintDiff>::Error(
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
        const auto found =
            std::find_if(summaries.begin(), summaries.end(),
                         [&](const auto& summary) { return summary.asset_id == asset_id; });
        return found == summaries.end() ? std::string{} : found->relative_path;
    };
    return project::diff_blueprint_assets(left.value(), path_for(before), right.value(),
                                          path_for(after));
}

Result<blueprint::FunctionSignature> ProjectService::inspect_function_signature(
    const std::string& project_id, const project::AssetId& asset_id) const {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end())
            return Result<blueprint::FunctionSignature>::Error(
                app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                           "Open the project first."));
        handle = found->second;
    }
    std::lock_guard<std::mutex> lock(handle->mutex);
    auto asset = handle->workspace.load_working_asset(asset_id);
    if (!asset.ok()) return Result<blueprint::FunctionSignature>::Error(asset.status());
    if (asset.value().asset_type != "function_blueprint") {
        return Result<blueprint::FunctionSignature>::Error(
            app_status(ErrorCode::kTypeMismatch, "asset is not a function blueprint", "asset_type",
                       "Select a function_blueprint asset."));
    }
    return Result<blueprint::FunctionSignature>::Ok(asset.value().language.callable);
}

Result<std::vector<blueprint::InterfaceBindingSpec>> ProjectService::list_interface_bindings(
    const std::string& project_id, const project::AssetId& asset_id) const {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end()) {
            return Result<std::vector<blueprint::InterfaceBindingSpec>>::Error(
                app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                           "Open the project first."));
        }
        handle = found->second;
    }
    std::lock_guard<std::mutex> lock(handle->mutex);
    auto asset = handle->workspace.load_working_asset(asset_id);
    if (!asset.ok())
        return Result<std::vector<blueprint::InterfaceBindingSpec>>::Error(asset.status());
    return Result<std::vector<blueprint::InterfaceBindingSpec>>::Ok(
        asset.value().language.interface_bindings);
}

void ProjectService::maybe_autosave_locked(ProjectHandle& handle,
                               const std::vector<project::AssetId>& affected_assets) {
        ++handle.transactions_since_autosave;
        const auto now = std::chrono::steady_clock::now();
        const bool count_due =
            config.project_autosave_transaction_threshold != 0U &&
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

}  // namespace openocean::app::engine
