#pragma once
#include <shared_mutex>

#include "catalog.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "project_types.hpp"
#include "run_resources.hpp"
#include "run_types.hpp"
#include "session_types.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
class SessionService;
class ProjectService;
class GraphEditor;
class RunService;
class PluginService;
class ObservationService;
class RunPreparation {
public:
    RunPreparation(
        const EngineConfig& config_input,
        std::shared_ptr<process::ProcessWorkerBudget> budget_input,
        std::shared_ptr<std::shared_mutex> gate_input = std::make_shared<std::shared_mutex>())
        : store_gate(std::move(gate_input)),
          config(config_input),
          worker_budget(std::move(budget_input)) {}
    [[nodiscard]] Result<std::vector<BlueprintNodeTemplate>> list_templates() const;
    [[nodiscard]] Result<ProductCompileCatalog> build_compile_catalog() const;
    [[nodiscard]] std::vector<diagnostics::Diagnostic> validate_socket_graph(
        const blueprint::Graph& graph,
        const std::unordered_map<std::string, runtime::RunContext::DataPayload>& payloads) const;
    [[nodiscard]] compiler::ProgramCompileResult compile_working_project(
        const compiler::BlueprintProgramCompiler& compiler, const project::BlueprintAsset& root,
        const project::ProjectWorkspace& workspace, const compiler::CompileOptions& options,
        const std::set<std::string>& external_call_targets) const;
    [[nodiscard]] Status validate_edit(const blueprint::Graph& graph) const;
    [[nodiscard]] Status resolve_composite_nodes(blueprint::Graph& graph,
                                                 std::vector<PreparedComposite>& composites) const;
    [[nodiscard]] Status attach_composite_programs(
        compiler::ExecutionPlan& plan, const std::vector<PreparedComposite>& composites,
        const types::TypeRegistry& type_registry,
        const compiler::CompileOptions& compile_options) const;
    [[nodiscard]] Status prepare_runtime(
        const std::string& run_id, blueprint::Graph& graph,
        const std::unordered_map<std::string, runtime::RunContext::DataPayload>& payloads,
        artifact::SharedArtifactStore& artifact_store, process::ProcessPoolManager& pool,
        runtime::NodeExecutorRegistry& executors,
        simulation::StatefulExecutorFactoryRegistry& stateful_executors,
        const concurrency::CancellationToken& run_cancellation) const;
    [[nodiscard]] Status prepare_composite_runtime(
        const std::string& run_id, compiler::ExecutionPlan& plan,
        artifact::SharedArtifactStore& artifact_store, process::ProcessPoolManager& pool,
        runtime::NodeExecutorRegistry& executors,
        simulation::StatefulExecutorFactoryRegistry& stateful_executors,
        const concurrency::CancellationToken& run_cancellation) const;

private:
    Result<std::vector<BlueprintNodeTemplate>> list_templates_locked() const;
    std::shared_ptr<std::shared_mutex> store_gate;
    const EngineConfig& config;
    std::shared_ptr<process::ProcessWorkerBudget> worker_budget;
};

}  // namespace openocean::app::engine
