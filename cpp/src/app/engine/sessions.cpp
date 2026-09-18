#include "sessions.hpp"

#include <filesystem>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "diagnostics.hpp"
#include "document.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/blueprint/document.hpp"
#include "openocean/blueprint/graph.hpp"
#include "preparation.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
SessionEdit::SessionEdit(SessionService& owner_input, const SessionState& session)
    : document(session.document),
      project_binding(session.project_binding),
      summary(session.summary),
      owner(&owner_input),
      session_id(session.summary.session_id),
      incarnation(session.incarnation),
      initial_revision(session.document.revision),
      initial_digest(session.document.content_digest) {}
SessionEdit::SessionEdit(SessionEdit&& other) noexcept
    : document(std::move(other.document)),
      project_binding(std::move(other.project_binding)),
      summary(std::move(other.summary)),
      owner(std::exchange(other.owner, nullptr)),
      session_id(std::move(other.session_id)),
      incarnation(other.incarnation),
      initial_revision(other.initial_revision),
      initial_digest(std::move(other.initial_digest)) {}
SessionEdit::~SessionEdit() {
    if (owner) owner->release_edit(*this);
}

Result<SessionEdit> SessionService::begin_edit(const std::string& session_id,
                                               bool allow_project_binding) {
    std::lock_guard lock(mutex);
    auto it = entries.find(lookup_session_id(session_id));
    if (it == entries.end())
        return Result<SessionEdit>::Error(
            app_status(ErrorCode::kInvalidArgument, "session does not exist: " + session_id,
                       "session_id", "Create a session before editing."));
    auto& session = it->second;
    if (running(session.summary.lifecycle) ||
        session.summary.lifecycle == SessionLifecycle::kPaused)
        return Result<SessionEdit>::Error(
            app_status(ErrorCode::kInvalidArgument, "cannot edit a running or paused session",
                       "session.lifecycle", "Cancel or complete the active run before editing."));
    if (session.transaction_in_progress || session.edit_in_progress)
        return Result<SessionEdit>::Error(app_status(
            ErrorCode::kInvalidArgument, "session already has an edit or transaction in progress",
            "session.edit_in_progress",
            "Wait for the current edit to finish, then reload its revision."));
    if (!allow_project_binding && session.project_binding)
        return Result<SessionEdit>::Error(
            app_status(ErrorCode::kInvalidArgument,
                       "project-bound document must be changed through a transaction",
                       "session.project_binding",
                       "Use apply_graph_patch so changes enter the project journal."));
    SessionEdit edit(*this, session);  // Copy may fail before reservation is published.
    session.edit_in_progress = true;
    return Result<SessionEdit>::Ok(std::move(edit));
}
void SessionService::release_edit(const SessionEdit& edit) noexcept {
    std::lock_guard lock(mutex);
    const auto it = entries.find(edit.session_id);
    if (it != entries.end() && it->second.incarnation == edit.incarnation)
        it->second.edit_in_progress = false;
}
Status SessionService::commit_edit(SessionEdit& edit, blueprint::BlueprintDocument candidate) {
    if (edit.owner != this)
        return app_status(
            ErrorCode::kInvalidArgument, "edit reservation belongs to another session service",
            "session.edit_owner", "Use the service that created the edit reservation.");
    auto published = candidate;  // Complete allocations before mutating authoritative state.
    auto published_summary = edit.summary;
    published_summary.graph_id = candidate.graph.id;
    published_summary.graph_revision = candidate.revision;
    auto edited_summary = published_summary;
    std::lock_guard lock(mutex);
    const auto it = entries.find(edit.session_id);
    if (it == entries.end() || it->second.incarnation != edit.incarnation ||
        !it->second.edit_in_progress || it->second.transaction_in_progress ||
        it->second.project_binding.has_value() || running(it->second.summary.lifecycle) ||
        it->second.summary.lifecycle == SessionLifecycle::kPaused ||
        it->second.document.revision != edit.initial_revision ||
        it->second.document.content_digest != edit.initial_digest)
        return app_status(ErrorCode::kInvalidArgument, "session changed during edit validation",
                          "session.revision",
                          "Reload the document and retry against its current revision.");
    auto& session = it->second;
    session.document = std::move(published);
    session.summary = std::move(published_summary);
    edit.document = std::move(candidate);
    edit.summary = std::move(edited_summary);
    return Status::Ok();
}
Status SessionService::refresh_edit(SessionEdit& edit) {
    if (edit.owner != this)
        return app_status(
            ErrorCode::kInvalidArgument, "edit reservation belongs to another session service",
            "session.edit_owner", "Use the service that created the edit reservation.");
    std::lock_guard lock(mutex);
    const auto it = entries.find(edit.session_id);
    if (it == entries.end() || it->second.incarnation != edit.incarnation ||
        !it->second.edit_in_progress)
        return app_status(ErrorCode::kInvalidArgument, "session identity changed during edit",
                          "session_id", "Reload the current session before editing.");
    edit.document = it->second.document;
    edit.project_binding = it->second.project_binding;
    edit.summary = it->second.summary;
    return Status::Ok();
}
Result<SessionSummary> SessionService::create_session(std::string session_id,
                                                      blueprint::Graph initial_graph) {
    if (!valid_id(session_id))
        return Result<SessionSummary>::Error(
            app_status(ErrorCode::kInvalidArgument, "session id is invalid", "session_id",
                       "Use letters, digits, dot, dash or underscore."));
    {
        std::lock_guard lock(mutex);
        if (entries.contains(lookup_session_id(session_id)))
            return Result<SessionSummary>::Error(
                app_status(ErrorCode::kInvalidArgument, "session already exists: " + session_id,
                           "session_id", "Use a unique session id."));
    }
    if (initial_graph.id.empty()) {
        initial_graph.id = session_id + ".graph";
        if (initial_graph.metadata.name.empty()) initial_graph.metadata.name = session_id;
    }
    auto document = blueprint::BlueprintDocument::from_graph(std::move(initial_graph));
    if (document.is_error()) return Result<SessionSummary>::Error(document.status());
    auto valid = preparation.validate_edit(document.value().graph);
    if (!valid.ok()) return Result<SessionSummary>::Error(valid);
    SessionState session;
    session.document = std::move(document).value();
    session.summary.session_id = session_id;
    session.summary.graph_id = session.document.graph.id;
    session.summary.graph_revision = session.document.revision;
    session.summary.lifecycle = SessionLifecycle::kIdle;
    auto summary = session.summary;
    std::lock_guard lock(mutex);
    if (entries.contains(lookup_session_id(session_id)))
        return Result<SessionSummary>::Error(app_status(ErrorCode::kInvalidArgument,
                                                        "session already exists: " + session_id,
                                                        "session_id", "Use a unique session id."));
    if (next_incarnation == 0)
        return Result<SessionSummary>::Error(
            app_status(ErrorCode::kResourceExhausted, "session incarnation budget exhausted",
                       "session_id", "Restart the Engine before creating another session."));
    session.incarnation = next_incarnation++;
    entries.emplace(contracts::SessionId(std::move(session_id)), std::move(session));
    return Result<SessionSummary>::Ok(std::move(summary));
}
Status SessionService::close_session(const std::string& session_id) {
    std::lock_guard lock(mutex);
    auto it = entries.find(lookup_session_id(session_id));
    if (it == entries.end())
        return app_status(ErrorCode::kInvalidArgument, "session does not exist: " + session_id,
                          "session_id", "Close only existing sessions.");
    if (running(it->second.summary.lifecycle) ||
        it->second.summary.lifecycle == SessionLifecycle::kPaused ||
        it->second.transaction_in_progress || it->second.edit_in_progress)
        return app_status(ErrorCode::kInvalidArgument,
                          "cannot close a running, editing or transacting session",
                          "session.lifecycle",
                          "Finish the edit or cancel the active run before closing the session.");
    entries.erase(it);
    return Status::Ok();
}
std::vector<SessionSummary> SessionService::list_sessions() const {
    std::lock_guard lock(mutex);
    std::vector<SessionSummary> out;
    out.reserve(entries.size());
    for (const auto& [_, session] : entries) out.push_back(make_summary(session));
    return out;
}
Status SessionService::set_graph_json(const std::string& session_id, std::string_view graph_json) {
    auto graph = parse_graph_json(graph_json);
    if (graph.is_error()) return graph.status();
    return set_graph(session_id, std::move(graph).value());
}
Status SessionService::set_graph(const std::string& session_id, blueprint::Graph graph) {
    auto edit = begin_edit(session_id, false);
    if (edit.is_error()) return edit.status();
    auto candidate = edit.value().document;
    candidate.graph = std::move(graph);
    candidate.node_payloads.clear();
    candidate.parameters.clear();
    auto status = candidate.validate();
    if (!status.ok()) return status;
    status = preparation.validate_edit(candidate.graph);
    if (!status.ok()) return status;
    status = candidate.refresh_content_digest();
    if (!status.ok()) return status;
    if (candidate.content_digest == edit.value().document.content_digest) return Status::Ok();
    candidate.revision = edit.value().document.revision + 1U;
    return commit_edit(edit.value(), std::move(candidate));
}
Result<std::string> SessionService::export_graph_json(const std::string& session_id) const {
    auto graph = export_graph(session_id);
    if (!graph.ok()) return Result<std::string>::Error(graph.status());
    return Result<std::string>::Ok(graph.value().to_json());
}
Result<blueprint::Graph> SessionService::export_graph(const std::string& session_id) const {
    blueprint::Graph graph;
    {
        std::lock_guard lock(mutex);
        const auto it = entries.find(lookup_session_id(session_id));
        if (it == entries.end())
            return Result<blueprint::Graph>::Error(
                app_status(ErrorCode::kInvalidArgument, "session does not exist: " + session_id,
                           "session_id", "Create a session before exporting its graph."));
        graph = it->second.document.graph;
    }
    return Result<blueprint::Graph>::Ok(std::move(graph));
}
Status SessionService::set_blueprint_document_json(const std::string& session_id,
                                                   std::string_view document_json) {
    auto document = blueprint::BlueprintDocument::from_json(document_json);
    if (document.is_error()) return document.status();
    return set_blueprint_document(session_id, std::move(document).value());
}
Status SessionService::set_blueprint_document(const std::string& session_id,
                                              blueprint::BlueprintDocument document) {
    auto valid = document.validate();
    if (!valid.ok()) return valid;
    auto edit = begin_edit(session_id, false);
    if (edit.is_error()) return edit.status();
    valid = preparation.validate_edit(document.graph);
    if (!valid.ok()) return valid;
    return commit_edit(edit.value(), std::move(document));
}
Result<std::string> SessionService::export_blueprint_document_json(
    const std::string& session_id) const {
    auto document = export_blueprint_document(session_id);
    if (!document.ok()) return Result<std::string>::Error(document.status());
    return Result<std::string>::Ok(document.value().to_json());
}
Result<blueprint::BlueprintDocument> SessionService::export_blueprint_document(
    const std::string& session_id) const {
    blueprint::BlueprintDocument document;
    {
        std::lock_guard lock(mutex);
        const auto it = entries.find(lookup_session_id(session_id));
        if (it == entries.end())
            return Result<blueprint::BlueprintDocument>::Error(
                app_status(ErrorCode::kInvalidArgument, "session does not exist: " + session_id,
                           "session_id", "Create a session before exporting its document."));
        document = it->second.document;
    }
    return Result<blueprint::BlueprintDocument>::Ok(std::move(document));
}
SessionSummary SessionService::make_summary(const SessionState& session) const {
    return session.summary;
}
Status SessionService::apply_patch(SessionEdit& edit, const GraphPatch& patch) {
    if (edit.owner != this)
        return app_status(
            ErrorCode::kInvalidArgument, "edit reservation belongs to another session service",
            "session.edit_owner", "Use the service that created the edit reservation.");
    if (edit.project_binding)
        return app_status(ErrorCode::kInvalidArgument,
                          "bound asset requires an authoritative project transaction",
                          "session.project_binding", "Apply the patch through GraphEditor.");
    auto applied = blueprint::apply_patch(edit.document, patch);
    if (applied.is_error()) return applied.status();
    if (!applied.value().changed) return Status::Ok();
    auto valid = preparation.validate_edit(applied.value().document.graph);
    if (!valid.ok()) return valid;
    return commit_edit(edit, std::move(applied).value().document);
}
}  // namespace openocean::app::engine
