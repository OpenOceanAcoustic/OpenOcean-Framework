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
#include "projects.hpp"
#include "resources.hpp"
#include "sessions.hpp"
#include "snapshot.hpp"
#include "templates.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<std::vector<project::TransactionRecord>> ProjectService::project_history(
    const std::string& project_id) const {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end())
            return Result<std::vector<project::TransactionRecord>>::Error(
                app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                           "Open the project before reading history."));
        handle = found->second;
    }
    std::lock_guard<std::mutex> project_lock(handle->mutex);
    return Result<std::vector<project::TransactionRecord>>::Ok(handle->workspace.history());
}

Status ProjectService::bind_session_to_asset(const std::string& session_id,
                                             const std::string& project_id,
                                             const project::AssetId& asset_id) {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end())
            return app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                              "Open the project before binding sessions.");
        handle = found->second;
    }
    blueprint::BlueprintDocument document;
    {
        std::lock_guard<std::mutex> project_lock(handle->mutex);
        auto asset = handle->workspace.load_working_asset(asset_id);
        if (asset.is_error()) return asset.status();
        document = std::move(asset).value().document;
    }
    std::lock_guard<std::mutex> lock(mutex);
    auto session = sessions.entries.find(session_id);
    if (session == sessions.entries.end())
        return app_status(ErrorCode::kInvalidArgument, "session does not exist", "session_id",
                          "Create a session before binding a project asset.");
    if (session->second.transaction_in_progress || session->second.edit_in_progress ||
        running(session->second.summary.lifecycle) ||
        session->second.summary.lifecycle == SessionLifecycle::kPaused) {
        return app_status(ErrorCode::kInvalidArgument, "session has active work",
                          "session.lifecycle", "Finish or cancel runs before rebinding.");
    }
    session->second.document = document;
    session->second.summary.graph_id = document.graph.id;
    session->second.summary.graph_revision = document.revision;
    session->second.project_binding = ProjectBinding{
        .project_id = project_id,
        .asset_id = asset_id,
        .loaded_revision = document.revision,
        .loaded_digest = document.content_digest,
    };
    return Status::Ok();
}

}  // namespace openocean::app::engine
