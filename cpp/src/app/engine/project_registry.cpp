#include "preparation.hpp"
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
Result<ProjectSummary> ProjectService::create_project(const fs::path& root, std::string name) {
    auto store = project::ProjectStore::create(project::ProjectCreateOptions{
        .root = root, .name = std::move(name), .asset_id_generator = {}});
    if (store.is_error()) return Result<ProjectSummary>::Error(store.status());
    auto workspace = project::ProjectWorkspace::open(std::move(store).value());
    if (workspace.is_error()) return Result<ProjectSummary>::Error(workspace.status());
    auto handle = std::make_shared<ProjectHandle>(std::move(workspace).value());
    handle->workspace.set_asset_validator(
        [catalog = &preparation](const project::BlueprintAsset& asset) {
            return catalog->validate_edit(asset.document.graph);
        });
    const auto project_id = handle->workspace.store().manifest().project_id.value();
    ProjectSummary summary{
        .project_id = project_id,
        .name = handle->workspace.store().manifest().name,
        .root = handle->workspace.store().root(),
        .mode = handle->workspace.store().mode(),
        .journal_sequence = handle->workspace.sequence(),
        .active_asset_count = handle->workspace.list_working_assets().size(),
        .transactions_since_autosave = 0,
        .autosave_healthy = true,
        .autosave_error = {},
    };
    std::lock_guard<std::mutex> lock(mutex);
    if (entries.contains(project_id))
        return Result<ProjectSummary>::Error(
            app_status(ErrorCode::kInvalidArgument, "project is already open: " + project_id,
                       "project_id", "Reuse or close the existing project handle."));
    entries.emplace(project_id, std::move(handle));
    return Result<ProjectSummary>::Ok(std::move(summary));
}

Result<ProjectSummary> ProjectService::open_project(const fs::path& root,
                                                     project::ProjectOpenMode mode) {
    auto store = project::ProjectStore::open(root, mode);
    if (store.is_error()) return Result<ProjectSummary>::Error(store.status());
    auto workspace = project::ProjectWorkspace::open(std::move(store).value());
    if (workspace.is_error()) return Result<ProjectSummary>::Error(workspace.status());
    auto handle = std::make_shared<ProjectHandle>(std::move(workspace).value());
    handle->workspace.set_asset_validator(
        [catalog = &preparation](const project::BlueprintAsset& asset) {
            return catalog->validate_edit(asset.document.graph);
        });
    const auto project_id = handle->workspace.store().manifest().project_id.value();
    ProjectSummary summary{
        .project_id = project_id,
        .name = handle->workspace.store().manifest().name,
        .root = handle->workspace.store().root(),
        .mode = handle->workspace.store().mode(),
        .journal_sequence = handle->workspace.sequence(),
        .active_asset_count = handle->workspace.list_working_assets().size(),
        .transactions_since_autosave = 0,
        .autosave_healthy = true,
        .autosave_error = {},
    };
    std::lock_guard<std::mutex> lock(mutex);
    if (entries.contains(project_id))
        return Result<ProjectSummary>::Error(
            app_status(ErrorCode::kInvalidArgument, "project is already open: " + project_id,
                       "project_id", "Reuse or close the existing project handle."));
    entries.emplace(project_id, std::move(handle));
    return Result<ProjectSummary>::Ok(std::move(summary));
}

Status ProjectService::close_project(const std::string& project_id) {
    std::lock_guard<std::mutex> lock(mutex);
    const auto found = entries.find(project_id);
    if (found == entries.end())
        return app_status(ErrorCode::kFileNotFound, "project is not open: " + project_id,
                          "project_id", "Open the project before closing it.");
    for (const auto& [unused, session] : sessions.entries) {
        (void)unused;
        if (session.project_binding.has_value() &&
            session.project_binding->project_id == project_id) {
            return app_status(ErrorCode::kInvalidArgument, "project still has bound sessions",
                              "project_id", "Close bound sessions before closing the project.");
        }
    }
    entries.erase(found);
    return Status::Ok();
}

Result<ProjectSummary> ProjectService::project_status(const std::string& project_id) const {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end())
            return Result<ProjectSummary>::Error(
                app_status(ErrorCode::kFileNotFound, "project is not open: " + project_id,
                           "project_id", "Open the project before querying it."));
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return Result<ProjectSummary>::Ok(ProjectSummary{
        .project_id = project_id,
        .name = handle->workspace.store().manifest().name,
        .root = handle->workspace.store().root(),
        .mode = handle->workspace.store().mode(),
        .journal_sequence = handle->workspace.sequence(),
        .active_asset_count = handle->workspace.list_working_assets().size(),
        .transactions_since_autosave = handle->transactions_since_autosave,
        .autosave_healthy = handle->autosave_healthy,
        .autosave_error = handle->autosave_error,
    });
}

Result<std::vector<project::WorkingAssetSummary>> ProjectService::list_blueprint_assets(
    const std::string& project_id, bool include_deleted) const {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end()) {
            return Result<std::vector<project::WorkingAssetSummary>>::Error(
                app_status(ErrorCode::kFileNotFound, "project is not open: " + project_id,
                           "project_id", "Open the project before listing assets."));
        }
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return Result<std::vector<project::WorkingAssetSummary>>::Ok(
        handle->workspace.list_working_assets(include_deleted));
}

Result<project::BlueprintAsset> ProjectService::get_blueprint_asset(
    const std::string& project_id, const project::AssetId& asset_id) const {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end()) {
            return Result<project::BlueprintAsset>::Error(
                app_status(ErrorCode::kFileNotFound, "project is not open: " + project_id,
                           "project_id", "Open the project before reading assets."));
        }
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return handle->workspace.load_working_asset(asset_id);
}


}  // namespace openocean::app::engine
