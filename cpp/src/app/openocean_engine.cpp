#include "openocean/app/openocean_engine.hpp"

#include "engine/diagnostics.hpp"
#include "engine/editor.hpp"
#include "engine/execution.hpp"
#include "engine/observation.hpp"
#include "engine/plugins.hpp"
#include "engine/preparation.hpp"
#include "engine/projects.hpp"
#include "engine/sessions.hpp"
#include "openocean/provenance/provenance_writer.hpp"
namespace openocean::app {
namespace fs = std::filesystem;
using namespace engine;
struct OpenOceanEngine::Impl {
    RunResources resources;
    std::mutex gate;
    RunPreparation preparation;
    SessionService sessions;
    ProjectService projects;
    GraphEditor editor;
    RunService execution;
    PluginService plugins;
    ObservationService observation;
    explicit Impl(EngineConfig config)
        : resources(std::move(config)),
          preparation(resources.config, resources.worker_budget, resources.plugin_store_gate),
          sessions(gate, preparation),
          projects(resources.config, gate, sessions, preparation),
          editor(resources.config, gate, sessions, projects, preparation),
          execution(resources.config, gate, sessions, projects, preparation, resources),
          plugins(resources.config, gate, projects, execution),
          observation(execution, resources.config.performance.trace_cache_bytes) {}
};
OpenOceanEngine::OpenOceanEngine(EngineConfig config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}
OpenOceanEngine::~OpenOceanEngine() = default;
nlohmann::json OpenOceanEngine::performance_policy() const {
    return impl_->resources.config.performance.to_json();
}
Result<nlohmann::json> OpenOceanEngine::plugin_catalog(bool refresh) {
    return impl_->preparation.catalog_description(refresh);
}
nlohmann::json OpenOceanEngine::faults() const { return impl_->execution.read_faults(); }
Status OpenOceanEngine::retry_run_faults(const std::string& run_id) {
    return impl_->execution.retry_faults(run_id);
}
Result<nlohmann::json> OpenOceanEngine::plugin_editor_description(std::string_view id,
                                                                  std::string_view version) const {
    return impl_->preparation.editor_description(id, version);
}
Result<SessionSummary> OpenOceanEngine::create_session(std::string session_id,
                                                       blueprint::Graph initial_graph) {
    return impl_->sessions.create_session(std::move(session_id), std::move(initial_graph));
}
Status OpenOceanEngine::close_session(const std::string& session_id) {
    return impl_->sessions.close_session(session_id);
}
std::vector<SessionSummary> OpenOceanEngine::list_sessions() const {
    return impl_->sessions.list_sessions();
}
Result<ProjectSummary> OpenOceanEngine::create_project(const fs::path& root, std::string name) {
    return impl_->projects.create_project(root, std::move(name));
}
Result<ProjectSummary> OpenOceanEngine::open_project(const fs::path& root,
                                                     project::ProjectOpenMode mode) {
    return impl_->projects.open_project(root, std::move(mode));
}
Status OpenOceanEngine::close_project(const std::string& project_id) {
    return impl_->projects.close_project(project_id);
}
Result<ProjectSummary> OpenOceanEngine::project_status(const std::string& project_id) const {
    return impl_->projects.project_status(project_id);
}
Result<std::vector<project::WorkingAssetSummary>> OpenOceanEngine::list_blueprint_assets(
    const std::string& project_id, bool include_deleted) const {
    return impl_->projects.list_blueprint_assets(project_id, std::move(include_deleted));
}
Result<project::BlueprintAsset> OpenOceanEngine::get_blueprint_asset(
    const std::string& project_id, const project::AssetId& asset_id) const {
    return impl_->projects.get_blueprint_asset(project_id, asset_id);
}
Result<project::TransactionResult> OpenOceanEngine::create_blueprint_asset(
    const std::string& project_id, project::BlueprintAsset asset, fs::path relative_path,
    std::string author, std::optional<std::uint64_t> expected_sequence) {
    return impl_->projects.create_blueprint_asset(project_id, std::move(asset),
                                                  std::move(relative_path), std::move(author),
                                                  std::move(expected_sequence));
}
Result<project::TransactionResult> OpenOceanEngine::rename_blueprint_asset(
    const std::string& project_id, const project::AssetId& asset_id, std::string display_name,
    fs::path relative_path, std::string author, std::optional<std::uint64_t> expected_revision) {
    return impl_->projects.rename_blueprint_asset(project_id, asset_id, std::move(display_name),
                                                  std::move(relative_path), std::move(author),
                                                  std::move(expected_revision));
}
Result<project::TransactionResult> OpenOceanEngine::delete_blueprint_asset(
    const std::string& project_id, const project::AssetId& asset_id, std::string author,
    std::optional<std::uint64_t> expected_revision) {
    return impl_->projects.delete_blueprint_asset(project_id, asset_id, std::move(author),
                                                  std::move(expected_revision));
}
Result<project::TransactionResult> OpenOceanEngine::restore_blueprint_asset(
    const std::string& project_id, const project::AssetId& asset_id, std::string author) {
    return impl_->projects.restore_blueprint_asset(project_id, asset_id, std::move(author));
}
Result<project::TransactionResult> OpenOceanEngine::update_blueprint_language_contract(
    const std::string& project_id, const project::AssetId& asset_id,
    blueprint::BlueprintLanguageContract language, std::string author,
    std::optional<std::uint64_t> expected_revision) {
    return impl_->projects.update_blueprint_language_contract(
        project_id, asset_id, std::move(language), std::move(author), std::move(expected_revision));
}
Result<project::TransactionResult> OpenOceanEngine::apply_blueprint_transaction(
    const std::string& project_id, project::BlueprintTransaction transaction) {
    return impl_->projects.apply_blueprint_transaction(project_id, std::move(transaction));
}
Result<project::TransactionResult> OpenOceanEngine::undo_project_transaction(
    const std::string& project_id, std::string author) {
    return impl_->projects.undo_project_transaction(project_id, std::move(author));
}
Result<project::TransactionResult> OpenOceanEngine::redo_project_transaction(
    const std::string& project_id, std::string author) {
    return impl_->projects.redo_project_transaction(project_id, std::move(author));
}
Result<std::vector<project::TransactionRecord>> OpenOceanEngine::project_history(
    const std::string& project_id) const {
    return impl_->projects.project_history(project_id);
}
Status OpenOceanEngine::bind_session_to_asset(const std::string& session_id,
                                              const std::string& project_id,
                                              const project::AssetId& asset_id) {
    return impl_->projects.bind_session_to_asset(session_id, project_id, asset_id);
}
Status OpenOceanEngine::save_project_checkpoint(const std::string& project_id) {
    return impl_->projects.save_project_checkpoint(project_id);
}
Result<project::RecoveryCandidate> OpenOceanEngine::autosave_blueprint_asset(
    const std::string& project_id, const project::AssetId& asset_id) {
    return impl_->projects.autosave_blueprint_asset(project_id, asset_id);
}
Result<std::vector<project::RecoveryCandidate>> OpenOceanEngine::project_recovery_candidates(
    const std::string& project_id) const {
    return impl_->projects.project_recovery_candidates(project_id);
}
Result<project::TransactionResult> OpenOceanEngine::recover_blueprint_asset(
    const std::string& project_id, const project::AssetId& candidate_id, std::string author) {
    return impl_->projects.recover_blueprint_asset(project_id, candidate_id, std::move(author));
}
Status OpenOceanEngine::discard_project_recovery_candidate(const std::string& project_id,
                                                           const project::AssetId& candidate_id) {
    return impl_->projects.discard_project_recovery_candidate(project_id, candidate_id);
}
Result<std::size_t> OpenOceanEngine::empty_project_trash(const std::string& project_id) {
    return impl_->projects.empty_project_trash(project_id);
}
Result<project::BlueprintDiff> OpenOceanEngine::diff_blueprint_assets(
    const std::string& project_id, const project::AssetId& before,
    const project::AssetId& after) const {
    return impl_->projects.diff_blueprint_assets(project_id, before, after);
}
Status OpenOceanEngine::set_graph(const std::string& session_id, blueprint::Graph graph) {
    return impl_->sessions.set_graph(session_id, std::move(graph));
}
Result<blueprint::Graph> OpenOceanEngine::export_graph(const std::string& session_id) const {
    return impl_->sessions.export_graph(session_id);
}
Status OpenOceanEngine::set_blueprint_document(const std::string& session_id,
                                               blueprint::BlueprintDocument document) {
    return impl_->sessions.set_blueprint_document(session_id, std::move(document));
}
Result<blueprint::BlueprintDocument> OpenOceanEngine::export_blueprint_document(
    const std::string& session_id) const {
    return impl_->sessions.export_blueprint_document(session_id);
}
Status OpenOceanEngine::set_graph_json(const std::string& session_id, std::string_view graph_json) {
    return impl_->sessions.set_graph_json(session_id, std::move(graph_json));
}
Result<std::string> OpenOceanEngine::export_graph_json(const std::string& session_id) const {
    return impl_->sessions.export_graph_json(session_id);
}
Status OpenOceanEngine::set_blueprint_document_json(const std::string& session_id,
                                                    std::string_view document_json) {
    return impl_->sessions.set_blueprint_document_json(session_id, std::move(document_json));
}
Result<std::string> OpenOceanEngine::export_blueprint_document_json(
    const std::string& session_id) const {
    return impl_->sessions.export_blueprint_document_json(session_id);
}
Status OpenOceanEngine::apply_graph_patch(const std::string& session_id, const GraphPatch& patch) {
    return impl_->editor.apply_graph_patch(session_id, patch);
}
Status OpenOceanEngine::set_graph_execution_model(const std::string& session_id,
                                                  blueprint::GraphExecutionModel model,
                                                  std::optional<std::uint64_t> expected_revision) {
    return impl_->editor.set_graph_execution_model(session_id, std::move(model),
                                                   std::move(expected_revision));
}
api::RunnerResult OpenOceanEngine::validate_graph(const std::string& session_id) const {
    return impl_->editor.validate_graph(session_id);
}
api::RunnerResult OpenOceanEngine::validate_blueprint_asset(const std::string& project_id,
                                                            const project::AssetId& asset_id) {
    auto generated = project::AssetId::generate();
    if (!generated.ok()) return invalid_runner_result(generated.status().message(), "session_id");
    const auto session_id = "pbe05.validate." + generated.value().value();
    auto created = create_session(session_id);
    if (!created.ok()) return invalid_runner_result(created.status().message(), "session_id");
    auto bound = bind_session_to_asset(session_id, project_id, asset_id);
    if (!bound.ok()) {
        (void)close_session(session_id);
        return invalid_runner_result(bound.message(), "asset_id");
    }
    auto result = validate_graph(session_id);
    (void)close_session(session_id);
    return result;
}
Result<EngineRunStatus> OpenOceanEngine::run_blueprint_asset(const std::string& project_id,
                                                             const project::AssetId& asset_id,
                                                             RunOptions options) {
    auto generated = project::AssetId::generate();
    if (!generated.ok()) return Result<EngineRunStatus>::Error(generated.status());
    const auto session_id = "pbe05.run." + generated.value().value();
    auto created = create_session(session_id);
    if (!created.ok()) return Result<EngineRunStatus>::Error(created.status());
    auto bound = bind_session_to_asset(session_id, project_id, asset_id);
    if (!bound.ok()) {
        (void)close_session(session_id);
        return Result<EngineRunStatus>::Error(bound);
    }
    auto result = run_blocking(session_id, std::move(options));
    (void)close_session(session_id);
    return result;
}
Result<blueprint::FunctionSignature> OpenOceanEngine::inspect_function_signature(
    const std::string& project_id, const project::AssetId& asset_id) const {
    return impl_->projects.inspect_function_signature(project_id, asset_id);
}
Result<std::vector<blueprint::InterfaceBindingSpec>> OpenOceanEngine::list_interface_bindings(
    const std::string& project_id, const project::AssetId& asset_id) const {
    return impl_->projects.list_interface_bindings(project_id, asset_id);
}
Result<LanguageProgramStatus> OpenOceanEngine::language_program_status(
    const std::string& run_id) const {
    auto status = run_status(run_id);
    if (!status.ok()) return Result<LanguageProgramStatus>::Error(status.status());
    if (status.value().snapshot_path.empty())
        return Result<LanguageProgramStatus>::Error(
            app_status(ErrorCode::kFileNotFound, "run has no RunSnapshot", "run_id",
                       "Wait for the run to publish its snapshot."));
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(status.value().snapshot_path);
    if (!snapshot.ok()) return Result<LanguageProgramStatus>::Error(snapshot.status());
    LanguageProgramStatus value;
    value.run_id = run_id;
    const auto& attributes = snapshot.value().attributes;
    if (const auto it = attributes.find("language.root_asset_id"); it != attributes.end())
        value.root_asset_id = it->second;
    if (const auto it = attributes.find("language.program_digest"); it != attributes.end())
        value.program_digest = it->second;
    try {
        if (const auto it = attributes.find("language.callable_count"); it != attributes.end())
            value.callable_count = static_cast<std::size_t>(std::stoull(it->second));
        if (const auto it = attributes.find("language.interface_binding_count");
            it != attributes.end())
            value.interface_binding_count = static_cast<std::size_t>(std::stoull(it->second));
    } catch (const std::exception&) {
        return Result<LanguageProgramStatus>::Error(
            app_status(ErrorCode::kCacheCorrupt, "RunSnapshot language counters are malformed",
                       "snapshot.attributes", "Regenerate the RunSnapshot."));
    }
    return Result<LanguageProgramStatus>::Ok(std::move(value));
}
Result<std::vector<BlueprintNodeTemplate>> OpenOceanEngine::list_blueprint_node_templates() const {
    return impl_->editor.list_blueprint_node_templates();
}
Result<std::vector<AdapterRecommendation>> OpenOceanEngine::recommend_adapters(
    const std::string& source_schema_id, const std::string& target_schema_id) const {
    return impl_->editor.recommend_adapters(source_schema_id, target_schema_id);
}
Result<std::vector<BlueprintNodeTemplate>> OpenOceanEngine::list_blueprint_node_templates(
    const std::string& project_id) const {
    return impl_->editor.list_blueprint_node_templates(project_id);
}
Result<GraphMutationResult> OpenOceanEngine::create_node_from_template(
    const CreateNodeFromTemplateRequest& request) {
    auto result = impl_->editor.create_node_from_template(request);
    if (result.ok())
        result.value().graph_json = result.value().graph.to_json();  // Legacy public result DTO.
    return result;
}
Result<GraphMutationResult> OpenOceanEngine::create_flow_node(
    const CreateFlowNodeRequest& request) {
    auto result = impl_->editor.create_flow_node(request);
    if (result.ok())
        result.value().graph_json = result.value().graph.to_json();  // Legacy public result DTO.
    return result;
}
Result<GraphMutationResult> OpenOceanEngine::connect_blueprint_sockets(
    const ConnectBlueprintSocketsRequest& request) {
    auto result = impl_->editor.connect_blueprint_sockets(request);
    if (result.ok())
        result.value().graph_json = result.value().graph.to_json();  // Legacy public result DTO.
    return result;
}
Result<GraphMutationResult> OpenOceanEngine::connect_exec_sockets(
    const ConnectExecSocketsRequest& request) {
    auto result = impl_->editor.connect_exec_sockets(request);
    if (result.ok())
        result.value().graph_json = result.value().graph.to_json();  // Legacy public result DTO.
    return result;
}
Result<GraphMutationResult> OpenOceanEngine::connect_compatible_fields(
    const ConnectCompatibleFieldsRequest& request) {
    auto result = impl_->editor.connect_compatible_fields(request);
    if (result.ok())
        result.value().graph_json = result.value().graph.to_json();  // Legacy public result DTO.
    return result;
}
Result<GraphMutationResult> OpenOceanEngine::update_node_field_value(
    const UpdateNodeFieldValueRequest& request) {
    auto result = impl_->editor.update_node_field_value(request);
    if (result.ok())
        result.value().graph_json = result.value().graph.to_json();  // Legacy public result DTO.
    return result;
}
Result<GraphMutationResult> OpenOceanEngine::remove_blueprint_connection(
    const std::string& session_id, const std::string& edge_id) {
    auto result = impl_->editor.remove_blueprint_connection(session_id, edge_id);
    if (result.ok())
        result.value().graph_json = result.value().graph.to_json();  // Legacy public result DTO.
    return result;
}
Result<GraphMutationResult> OpenOceanEngine::create_value_control_for_socket(
    const CreateValueControlRequest& request) {
    auto result = impl_->editor.create_value_control_for_socket(request);
    if (result.ok())
        result.value().graph_json = result.value().graph.to_json();  // Legacy public result DTO.
    return result;
}
Result<GraphMutationResult> OpenOceanEngine::create_sink_for_socket(
    const CreateSocketSinkRequest& request) {
    auto result = impl_->editor.create_sink_for_socket(request);
    if (result.ok())
        result.value().graph_json = result.value().graph.to_json();  // Legacy public result DTO.
    return result;
}
Result<plugin::InstalledPluginPackage> OpenOceanEngine::install_plugin(
    const fs::path& apkg_root, plugin::PluginInstallMode mode) {
    return impl_->plugins.install_plugin(apkg_root, std::move(mode));
}
Result<plugin::RemovedPluginPackage> OpenOceanEngine::uninstall_plugin(
    const std::string& plugin_id, const std::string& plugin_version) {
    return impl_->plugins.uninstall_plugin(plugin_id, plugin_version);
}
Result<std::vector<plugin::PluginStoreEntry>> OpenOceanEngine::list_plugins() const {
    return impl_->plugins.list_plugins();
}
Result<plugin::ApkgPackage> OpenOceanEngine::inspect_plugin(const fs::path& apkg_root) const {
    return impl_->plugins.inspect_plugin(apkg_root);
}
Result<CompositePackageInspection> OpenOceanEngine::inspect_composite_package(
    const std::string& plugin_id, const std::string& plugin_version) const {
    auto result = impl_->plugins.inspect_composite_package(plugin_id, plugin_version);
    if (result.ok())
        for (const auto& [id, asset] : result.value().assets_by_id)
            result.value().asset_documents.emplace(id, asset.to_json());
    return result;
}
Result<CompositeDependencyGraph> OpenOceanEngine::resolve_package_dependency_graph(
    const std::string& plugin_id, const std::string& plugin_version) const {
    return impl_->plugins.resolve_package_dependency_graph(plugin_id, plugin_version);
}
Result<CompositeDerivationResult> OpenOceanEngine::derive_composite_to_project(
    DeriveCompositeRequest request) {
    return impl_->plugins.derive_composite_to_project(std::move(request));
}
Result<CompositeBuildResult> OpenOceanEngine::build_composite_package(
    BuildCompositeRequest request) {
    return impl_->plugins.build_composite_package(std::move(request));
}
plugin::ApkgValidationReport OpenOceanEngine::validate_composite_package(
    const fs::path& package_path, plugin::ApkgValidationProfile profile) const {
    return impl_->plugins.validate_composite_package(package_path, std::move(profile));
}
Result<plugin::ResolvedPluginRuntime> OpenOceanEngine::resolve_plugin_runtime(
    const std::string& plugin_id, const std::string& plugin_version) {
    return impl_->plugins.resolve_plugin_runtime(plugin_id, plugin_version);
}
Result<InstalledSample> OpenOceanEngine::load_installed_sample(
    const std::string& plugin_id, const std::string& plugin_version) const {
    auto sample = impl_->plugins.load_installed_sample(plugin_id, plugin_version);
    if (sample.ok()) {
        sample.value().graph_json = sample.value().document.graph.to_json();
        sample.value().blueprint_document_json = sample.value().document.to_json();
        sample.value().payload_json = sample.value().payload.dump();
    }
    return sample;
}
Result<RunHandle> OpenOceanEngine::start_run(const std::string& session_id, RunOptions options) {
    return impl_->execution.start_run(session_id, std::move(options));
}
Result<RunHandle> OpenOceanEngine::start_debug_run(const std::string& session_id,
                                                   debug::DebugSessionConfig config,
                                                   RunOptions options) {
    return impl_->execution.start_debug_run(session_id, std::move(config), std::move(options));
}
Result<EngineRunStatus> OpenOceanEngine::run_blocking(const std::string& session_id,
                                                      RunOptions options) {
    return impl_->execution.run_blocking(session_id, std::move(options));
}
Result<RunHandle> OpenOceanEngine::resume_run(const std::string& session_id, RunOptions options) {
    return impl_->execution.resume_run(session_id, std::move(options));
}
Status OpenOceanEngine::request_pause(const std::string& run_id, std::string reason) {
    return impl_->execution.request_pause(run_id, std::move(reason));
}
Status OpenOceanEngine::request_cancel(const std::string& run_id) {
    return impl_->execution.request_cancel(run_id);
}
Result<debug::DebugSessionStatus> OpenOceanEngine::debug_status(const std::string& id) const {
    return impl_->observation.debug_status(id);
}
Status OpenOceanEngine::set_debug_breakpoints(const std::string& id,
                                              std::vector<debug::DebugBreakpoint> values) {
    return impl_->execution.set_debug_breakpoints(id, std::move(values));
}
Status OpenOceanEngine::set_debug_watches(const std::string& id,
                                          std::vector<debug::DebugWatch> values) {
    return impl_->execution.set_debug_watches(id, std::move(values));
}
Status OpenOceanEngine::debug_continue(const std::string& id) {
    return impl_->execution.debug_continue(id);
}
Status OpenOceanEngine::debug_step_into(const std::string& id) {
    return impl_->execution.debug_step_into(id);
}
Status OpenOceanEngine::debug_step_over(const std::string& id) {
    return impl_->execution.debug_step_over(id);
}
Status OpenOceanEngine::debug_step_event(const std::string& id) {
    return impl_->execution.debug_step_event(id);
}
Status OpenOceanEngine::close_debug_session(const std::string& id) {
    return impl_->execution.close_debug_session(id);
}
Result<std::vector<debug::DebugCallFrame>> OpenOceanEngine::debug_call_stack(
    const std::string& id) const {
    return impl_->observation.debug_call_stack(id);
}
Result<std::vector<debug::DebugWatchValue>> OpenOceanEngine::debug_watch_values(
    const std::string& id) const {
    return impl_->observation.debug_watch_values(id);
}
Status OpenOceanEngine::submit_external_event(const std::string& run_id,
                                              simulation::SimulationEvent event) {
    return impl_->execution.submit_external_event(run_id, std::move(event));
}
Status OpenOceanEngine::close_external_event_input(const std::string& run_id) {
    return impl_->execution.close_external_event_input(run_id);
}
Result<simulation::SimulationStatus> OpenOceanEngine::simulation_status(
    const std::string& run_id) const {
    return impl_->observation.simulation_status(run_id);
}
Status OpenOceanEngine::request_shutdown() { return impl_->execution.request_shutdown(); }
Result<EngineRunStatus> OpenOceanEngine::run_status(const std::string& run_id) const {
    return impl_->observation.run_status(run_id);
}
EngineResourceStatus OpenOceanEngine::resource_status() const {
    return impl_->observation.resource_status();
}
Result<EngineEvents> OpenOceanEngine::events_since(const std::string& run_id,
                                                   std::uint64_t sequence,
                                                   std::size_t limit) const {
    return impl_->observation.events_since(run_id, sequence, limit);
}
Result<trace::TraceSummary> OpenOceanEngine::trace_summary(const std::string& run_id) const {
    return impl_->observation.trace_summary(run_id);
}
Result<trace::TraceEventPage> OpenOceanEngine::trace_events(
    const std::string& run_id, const trace::TraceEventQuery& query) const {
    return impl_->observation.trace_events(run_id, query);
}
Status OpenOceanEngine::build_report(const fs::path& snapshot_path,
                                     const fs::path& report_path) const {
    return impl_->observation.build_report(snapshot_path, report_path);
}
}  // namespace openocean::app
