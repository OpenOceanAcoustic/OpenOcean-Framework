#pragma once
#include "session_types.hpp"
#include "project_types.hpp"
#include "run_types.hpp"
#include "run_resources.hpp"
#include "catalog.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
class RunPreparation;
class ProjectService;
class GraphEditor;
class RunService;
class PluginService;
class ObservationService;
class SessionService {
public:
    SessionService(std::mutex& mutex_input, RunPreparation& preparation_input) : mutex(mutex_input), preparation(preparation_input) {}
    Result<SessionSummary> create_session(std::string session_id,
                                                       blueprint::Graph initial_graph);
    Status close_session(const std::string& session_id);
    std::vector<SessionSummary> list_sessions() const;
    Status set_graph_json(const std::string& session_id, std::string_view graph_json);
    Result<std::string> export_graph_json(const std::string& session_id) const;
    Status set_blueprint_document_json(const std::string& session_id,
                                                    std::string_view document_json);
    Result<std::string> export_blueprint_document_json(
    const std::string& session_id) const;
    [[nodiscard]] SessionSummary make_summary(const SessionState& session) const;
    [[nodiscard]] Status apply_patch_locked(SessionState& session, const GraphPatch& patch);
private:
    std::mutex& mutex;
    RunPreparation& preparation;
    std::unordered_map<std::string, SessionState> entries;
    friend class ProjectService;
    friend class GraphEditor;
    friend class RunService;
};

}  // namespace openocean::app::engine
