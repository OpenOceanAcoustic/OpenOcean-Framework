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
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<SessionSummary> SessionService::create_session(std::string session_id,
                                                       blueprint::Graph initial_graph) {
    if (!valid_id(session_id)) {
        return Result<SessionSummary>::Error(
            app_status(ErrorCode::kInvalidArgument, "session id is invalid", "session_id",
                       "Use letters, digits, dot, dash or underscore."));
    }

    std::lock_guard<std::mutex> lock(mutex);
    if (entries.find(session_id) != entries.end()) {
        return Result<SessionSummary>::Error(app_status(ErrorCode::kInvalidArgument,
                                                        "session already exists: " + session_id,
                                                        "session_id", "Use a unique session id."));
    }

    SessionState session;
    if (initial_graph.id.empty()) {
        initial_graph.id = session_id + ".graph";
        if (initial_graph.metadata.name.empty()) initial_graph.metadata.name = session_id;
        auto document = blueprint::BlueprintDocument::from_graph(std::move(initial_graph));
        if (document.is_error()) return Result<SessionSummary>::Error(document.status());
        session.document = std::move(document).value();
    } else {
        auto document = blueprint::BlueprintDocument::from_graph(std::move(initial_graph));
        if (document.is_error()) {
            return Result<SessionSummary>::Error(document.status());
        }
        session.document = std::move(document).value();
    }
    auto valid = preparation.validate_edit(session.document.graph);
    if (!valid.ok()) return Result<SessionSummary>::Error(valid);
    session.summary.session_id = session_id;
    session.summary.graph_id = session.document.graph.id;
    session.summary.graph_revision = session.document.revision;
    session.summary.lifecycle = SessionLifecycle::kIdle;
    auto summary = session.summary;
    entries.emplace(std::move(session_id), std::move(session));
    return Result<SessionSummary>::Ok(std::move(summary));
}

Status SessionService::close_session(const std::string& session_id) {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = entries.find(session_id);
    if (it == entries.end()) {
        return app_status(ErrorCode::kInvalidArgument, "session does not exist: " + session_id,
                          "session_id", "Close only existing sessions.");
    }
    if (running(it->second.summary.lifecycle) ||
        it->second.summary.lifecycle == SessionLifecycle::kPaused) {
        return app_status(ErrorCode::kInvalidArgument, "cannot close a running session",
                          "session.lifecycle", "Cancel the active run before closing the session.");
    }
    entries.erase(it);
    return Status::Ok();
}

std::vector<SessionSummary> SessionService::list_sessions() const {
    std::lock_guard<std::mutex> lock(mutex);
    std::vector<SessionSummary> out;
    out.reserve(entries.size());
    for (const auto& [_, session] : entries) {
        out.push_back(make_summary(session));
    }
    return out;
}

Status SessionService::set_graph_json(const std::string& session_id, std::string_view graph_json) {
    auto graph = parse_graph_json(graph_json);
    if (graph.is_error()) return graph.status();

    std::lock_guard<std::mutex> lock(mutex);
    auto it = entries.find(session_id);
    if (it == entries.end()) {
        return app_status(ErrorCode::kInvalidArgument, "session does not exist: " + session_id,
                          "session_id", "Create a session before setting its graph.");
    }
    if (running(it->second.summary.lifecycle) ||
        it->second.summary.lifecycle == SessionLifecycle::kPaused) {
        return app_status(ErrorCode::kInvalidArgument,
                          "cannot modify graph while the session is running", "session.lifecycle",
                          "Pause, cancel or wait for the active run before editing.");
    }
    if (it->second.project_binding.has_value()) {
        return app_status(ErrorCode::kInvalidArgument,
                          "project-bound session graph must be changed by transaction",
                          "session.project_binding",
                          "Use apply_graph_patch so the change enters the project journal.");
    }
    auto candidate = it->second.document;
    candidate.graph = std::move(graph).value();
    candidate.node_payloads.clear();
    candidate.parameters.clear();
    auto status = candidate.validate();
    if (!status.ok()) return status;
    status = preparation.validate_edit(candidate.graph);
    if (!status.ok()) return status;
    status = candidate.refresh_content_digest();
    if (!status.ok()) return status;
    if (candidate.content_digest == it->second.document.content_digest) return Status::Ok();
    candidate.revision = it->second.document.revision + 1U;
    it->second.document = std::move(candidate);
    it->second.summary.graph_id = it->second.document.graph.id;
    it->second.summary.graph_revision = it->second.document.revision;
    return Status::Ok();
}

Result<std::string> SessionService::export_graph_json(const std::string& session_id) const {
    std::lock_guard<std::mutex> lock(mutex);
    const auto it = entries.find(session_id);
    if (it == entries.end()) {
        return Result<std::string>::Error(
            app_status(ErrorCode::kInvalidArgument, "session does not exist: " + session_id,
                       "session_id", "Create a session before exporting its graph."));
    }
    return Result<std::string>::Ok(it->second.document.graph.to_json());
}

Status SessionService::set_blueprint_document_json(const std::string& session_id,
                                                    std::string_view document_json) {
    auto document = blueprint::BlueprintDocument::from_json(document_json);
    if (document.is_error()) return document.status();

    std::lock_guard<std::mutex> lock(mutex);
    auto it = entries.find(session_id);
    if (it == entries.end()) {
        return app_status(ErrorCode::kInvalidArgument, "session does not exist: " + session_id,
                          "session_id", "Create a session before setting its Blueprint document.");
    }
    if (running(it->second.summary.lifecycle) ||
        it->second.summary.lifecycle == SessionLifecycle::kPaused) {
        return app_status(ErrorCode::kInvalidArgument,
                          "cannot modify Blueprint document while the session is running",
                          "session.lifecycle",
                          "Pause, cancel or wait for the active run before editing.");
    }
    if (it->second.project_binding.has_value()) {
        return app_status(ErrorCode::kInvalidArgument,
                          "project-bound document cannot be replaced outside a transaction",
                          "session.project_binding", "Use a replace_document project transaction.");
    }
    auto valid = preparation.validate_edit(document.value().graph);
    if (!valid.ok()) return valid;
    it->second.document = std::move(document).value();
    it->second.summary.graph_id = it->second.document.graph.id;
    it->second.summary.graph_revision = it->second.document.revision;
    return Status::Ok();
}

Result<std::string> SessionService::export_blueprint_document_json(
    const std::string& session_id) const {
    std::lock_guard<std::mutex> lock(mutex);
    const auto it = entries.find(session_id);
    if (it == entries.end()) {
        return Result<std::string>::Error(
            app_status(ErrorCode::kInvalidArgument, "session does not exist: " + session_id,
                       "session_id", "Create a session before exporting its Blueprint document."));
    }
    return Result<std::string>::Ok(it->second.document.to_json());
}

[[nodiscard]] SessionSummary SessionService::make_summary(const SessionState& session) const {
        return session.summary;
    }

[[nodiscard]] Status SessionService::apply_patch_locked(SessionState& session, const GraphPatch& patch) {
        if (running(session.summary.lifecycle) ||
            session.summary.lifecycle == SessionLifecycle::kPaused) {
            return app_status(
                ErrorCode::kInvalidArgument, "cannot modify graph while the session is running",
                "session.lifecycle", "Pause, cancel or wait for the active run before editing.");
        }

        auto applied = blueprint::apply_patch(session.document, patch);
        if (applied.is_error()) return applied.status();
        if (!applied.value().changed) return Status::Ok();
        auto valid = preparation.validate_edit(applied.value().document.graph);
        if (!valid.ok()) return valid;
        session.document = std::move(applied).value().document;
        session.summary.graph_revision = session.document.revision;
        session.summary.graph_id = session.document.graph.id;
        return Status::Ok();
    }
}  // namespace openocean::app::engine
