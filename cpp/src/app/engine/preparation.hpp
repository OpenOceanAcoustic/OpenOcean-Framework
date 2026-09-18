#pragma once
#include <deque>
#include <shared_mutex>

#include "catalog.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/plugin/package_catalog.hpp"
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
          worker_budget(std::move(budget_input)),
          package_catalog(config_input.plugin_store_root,
                          config_input.performance.metadata_cache_bytes) {}
    [[nodiscard]] Result<std::vector<BlueprintNodeTemplate>> list_templates() const;
    [[nodiscard]] Result<std::shared_ptr<const ProductCompileCatalog>> build_compile_catalog(
        const std::shared_ptr<plugin::PackageInspectionSession>& inspection) const;
    [[nodiscard]] Status inspect_compile_packages(
        const blueprint::Graph& graph,
        const std::shared_ptr<plugin::PackageInspectionSession>& inspection) const;
    [[nodiscard]] Status inspect_project_packages(
        const project::ProjectWorkspace& workspace, const project::AssetId& root_asset_id,
        const std::shared_ptr<plugin::PackageInspectionSession>& inspection) const;
    [[nodiscard]] std::vector<diagnostics::Diagnostic> validate_socket_graph(
        const blueprint::Graph& graph,
        const std::unordered_map<std::string, runtime::RunContext::DataPayload>& payloads) const;
    [[nodiscard]] compiler::ProgramCompileResult compile_working_project(
        const compiler::BlueprintProgramCompiler& compiler, const project::BlueprintAsset& root,
        const project::ProjectWorkspace& workspace, const compiler::CompileOptions& options,
        const std::set<std::string>& external_call_targets) const;
    [[nodiscard]] Status validate_edit(const blueprint::Graph& graph) const;
    [[nodiscard]] Status resolve_composite_nodes(
        blueprint::Graph& graph, std::vector<PreparedComposite>& composites,
        const std::shared_ptr<plugin::PackageInspectionSession>& inspection = {}) const;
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
        const concurrency::CancellationToken& run_cancellation,
        const std::shared_ptr<plugin::PackageInspectionSession>& inspection = {}) const;
    [[nodiscard]] Status prepare_composite_runtime(
        const std::string& run_id, compiler::ExecutionPlan& plan,
        artifact::SharedArtifactStore& artifact_store, process::ProcessPoolManager& pool,
        runtime::NodeExecutorRegistry& executors,
        simulation::StatefulExecutorFactoryRegistry& stateful_executors,
        const concurrency::CancellationToken& run_cancellation,
        const std::shared_ptr<plugin::PackageInspectionSession>& inspection = {}) const;

    [[nodiscard]] Result<nlohmann::json> editor_description(std::string_view id,
                                                            std::string_view version) const {
        std::shared_lock lock(*store_gate);
        return package_catalog.editor_description(id, version);
    }
    [[nodiscard]] Result<nlohmann::json> catalog_description(bool refresh);
    void invalidate_catalog();

private:
    struct CachedProgram {
        std::string key;
        std::shared_ptr<const compiler::ExecutionPlan> plan;
        std::vector<diagnostics::Diagnostic> diagnostics;
    };
    Result<std::vector<BlueprintNodeTemplate>> list_templates_locked() const;
    mutable std::mutex catalog_mutex;
    mutable nlohmann::json compile_identity;
    mutable std::shared_ptr<const ProductCompileCatalog> compile_catalog;
    mutable std::mutex derived_mutex;
    mutable std::shared_ptr<const plugin::PackageCatalogSnapshot> derived_source;
    mutable std::vector<BlueprintNodeTemplate> derived_templates;
    mutable std::mutex program_cache_mutex;
    mutable std::deque<CachedProgram> program_cache;
    std::shared_ptr<std::shared_mutex> store_gate;
    const EngineConfig& config;
    std::shared_ptr<process::ProcessWorkerBudget> worker_budget;
    plugin::PackageCatalog package_catalog;
};

}  // namespace openocean::app::engine
