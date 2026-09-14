#pragma once
#include "openocean/contracts/identifiers.hpp"
#include "session_types.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
// Compatibility lookup boundary: malformed wire IDs cannot name a registered resource.
inline contracts::SessionId lookup_session_id(const std::string& wire) {
    auto parsed = contracts::SessionId::parse(wire);
    return parsed.ok() ? parsed.value() : contracts::SessionId{};
}
using Json = nlohmann::ordered_json;
class RunPreparation;
class ProjectService;
class GraphEditor;
class RunService;
class PluginService;
class ObservationService;
class SessionService;
// A scoped reservation protects one session identity while validation and project
// I/O run without the Engine coordination mutex. Only a local document is mutable.
class SessionEdit {
public:
    SessionEdit(const SessionEdit&) = delete;
    SessionEdit& operator=(const SessionEdit&) = delete;
    SessionEdit(SessionEdit&& other) noexcept;
    SessionEdit& operator=(SessionEdit&&) = delete;
    ~SessionEdit();
    blueprint::BlueprintDocument document;
    std::optional<ProjectBinding> project_binding;
    SessionSummary summary;

private:
    SessionEdit(SessionService& owner, const SessionState& session);
    SessionService* owner;
    contracts::SessionId session_id;
    std::uint64_t incarnation;
    std::uint64_t initial_revision;
    std::string initial_digest;
    friend class SessionService;
};
class SessionService {
public:
    SessionService(std::mutex& mutex_input, RunPreparation& preparation_input)
        : mutex(mutex_input), preparation(preparation_input) {}
    Result<SessionSummary> create_session(std::string session_id, blueprint::Graph initial_graph);
    Status close_session(const std::string& session_id);
    std::vector<SessionSummary> list_sessions() const;
    Status set_graph(const std::string& session_id, blueprint::Graph graph);
    Result<blueprint::Graph> export_graph(const std::string& session_id) const;
    Status set_blueprint_document(const std::string& session_id,
                                  blueprint::BlueprintDocument document);
    Result<blueprint::BlueprintDocument> export_blueprint_document(
        const std::string& session_id) const;
    Status set_graph_json(const std::string& session_id, std::string_view graph_json);
    Result<std::string> export_graph_json(const std::string& session_id) const;
    Status set_blueprint_document_json(const std::string& session_id,
                                       std::string_view document_json);
    Result<std::string> export_blueprint_document_json(const std::string& session_id) const;
    [[nodiscard]] SessionSummary make_summary(const SessionState& session) const;
    [[nodiscard]] Result<SessionEdit> begin_edit(const std::string& session_id,
                                                 bool allow_project_binding = true);
    [[nodiscard]] Status apply_patch(SessionEdit& edit, const GraphPatch& patch);
    [[nodiscard]] Status refresh_edit(SessionEdit& edit);

private:
    std::mutex& mutex;
    RunPreparation& preparation;
    std::unordered_map<contracts::SessionId, SessionState> entries;
    std::uint64_t next_incarnation = 1;
    [[nodiscard]] Status commit_edit(SessionEdit& edit, blueprint::BlueprintDocument candidate);
    void release_edit(const SessionEdit& edit) noexcept;
    friend class SessionEdit;
    friend class ProjectService;
    friend class GraphEditor;
    friend class RunService;
};

}  // namespace openocean::app::engine
