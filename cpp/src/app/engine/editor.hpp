#pragma once
#include "session_types.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
class RunPreparation;
class SessionService;
class SessionEdit;
class ProjectService;
class RunService;
class PluginService;
class ObservationService;
class GraphEditor {
public:
    GraphEditor(const EngineConfig& config_input, std::mutex& mutex_input,
                SessionService& sessions_input, ProjectService& projects_input,
                RunPreparation& preparation_input)
        : config(config_input),
          mutex(mutex_input),
          sessions(sessions_input),
          projects(projects_input),
          preparation(preparation_input) {}
    Status apply_graph_patch(const std::string& session_id, const GraphPatch& patch);
    Status set_graph_execution_model(const std::string& session_id,
                                     blueprint::GraphExecutionModel model,
                                     std::optional<std::uint64_t> expected_revision);
    api::RunnerResult validate_graph(const std::string& session_id) const;
    Result<std::vector<BlueprintNodeTemplate>> list_blueprint_node_templates() const;
    Result<std::vector<AdapterRecommendation>> recommend_adapters(
        const std::string& source_schema_id, const std::string& target_schema_id) const;
    Result<std::vector<BlueprintNodeTemplate>> list_blueprint_node_templates(
        const std::string& project_id) const;
    Result<GraphMutationResult> create_node_from_template(
        const CreateNodeFromTemplateRequest& request);
    Result<GraphMutationResult> create_flow_node(const CreateFlowNodeRequest& request);
    Result<GraphMutationResult> connect_blueprint_sockets(
        const ConnectBlueprintSocketsRequest& request);
    Result<GraphMutationResult> connect_exec_sockets(const ConnectExecSocketsRequest& request);
    Result<GraphMutationResult> connect_compatible_fields(
        const ConnectCompatibleFieldsRequest& request);
    Result<GraphMutationResult> update_node_field_value(const UpdateNodeFieldValueRequest& request);
    Result<GraphMutationResult> remove_blueprint_connection(const std::string& session_id,
                                                            const std::string& edge_id);
    Result<GraphMutationResult> create_value_control_for_socket(
        const CreateValueControlRequest& request);
    Result<GraphMutationResult> create_sink_for_socket(const CreateSocketSinkRequest& request);

private:
    Status apply_graph_patch(SessionEdit& edit, const GraphPatch& patch);
    Result<GraphMutationResult> create_node_from_template(
        const CreateNodeFromTemplateRequest& request, SessionEdit& edit);
    const EngineConfig& config;
    std::mutex& mutex;
    SessionService& sessions;
    ProjectService& projects;
    RunPreparation& preparation;
};

}  // namespace openocean::app::engine
