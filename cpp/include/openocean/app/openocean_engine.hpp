#pragma once
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/api/runner.hpp"
#include "openocean/artifact/shared_artifact_store.hpp"
#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
#include "openocean/blueprint/document.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/blueprint/patch.hpp"
#include "openocean/concurrency/thread_pool.hpp"
#include "openocean/core/field_path.hpp"
#include "openocean/plugin/certification.hpp"
#include "openocean/plugin/runtime_resolver.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/project/blueprint_diff.hpp"
#include "openocean/project/project_workspace.hpp"
#include "openocean/resource/performance_policy.hpp"
#include "openocean/resource/resource_ledger.hpp"
#include "openocean/runtime/execution_event.hpp"
#include "openocean/runtime/run_control.hpp"

namespace openocean::app {

enum class SessionLifecycle : std::uint8_t {
    kIdle = 0,
    kRunning,
    kPausing,
    kPaused,
    kCompleted,
    kFailed,
    kCancelled,
};

[[nodiscard]] std::string_view to_string(SessionLifecycle lifecycle) noexcept;

inline constexpr std::size_t kMaxActiveRuns = 4;
inline constexpr std::size_t kMaxManagedWorkers = 8;
inline constexpr std::size_t kMaxSharedArtifactBytes = 512U * 1024U * 1024U;

struct EngineConfig {
    resource::PerformancePolicy performance;
    std::filesystem::path workspace_root;
    std::filesystem::path plugin_store_root;
    std::filesystem::path cache_root;
    std::filesystem::path snapshot_root;
    std::filesystem::path report_root;
    std::filesystem::path trace_root;
    std::filesystem::path process_pool_root;
    std::filesystem::path export_root;
    std::size_t shared_artifact_budget_bytes = kMaxSharedArtifactBytes;
    std::size_t max_concurrent_runs = kMaxActiveRuns;
    std::size_t event_ring_capacity = 4096;
    std::size_t process_max_workers = kMaxManagedWorkers;
    std::size_t thread_pool_workers = 0;
    std::size_t thread_pool_io_workers = 0;
    std::chrono::milliseconds project_autosave_interval{30000};
    std::size_t project_autosave_transaction_threshold = 20;
};

using GraphPatchKind = blueprint::GraphPatchKind;
using GraphPatchOperation = blueprint::GraphPatchOperation;
using GraphPatch = blueprint::GraphPatch;

enum class SocketDirection : std::uint8_t {
    kInput = 0,
    kOutput,
};

enum class SocketValueKind : std::uint8_t {
    kAuto = 0,
    kNumber,
    kString,
    kBool,
    kEnum,
    kJson,
    kArray,
    kFilePath,
};

enum class SocketSinkKind : std::uint8_t {
    kSaveJson = 0,
    kSaveArtifact,
    kPlotPreview,
};

[[nodiscard]] std::string_view to_string(SocketDirection direction) noexcept;
[[nodiscard]] std::string_view to_string(SocketValueKind kind) noexcept;
[[nodiscard]] std::string_view to_string(SocketSinkKind kind) noexcept;
[[nodiscard]] Result<SocketValueKind> socket_value_kind_from_string(std::string_view text) noexcept;
[[nodiscard]] Result<SocketSinkKind> socket_sink_kind_from_string(std::string_view text) noexcept;

struct BlueprintSocketDescriptor {
    std::string socket_id;
    std::string node_template_id;
    std::string pin_id;
    std::string field_path;
    SocketDirection direction = SocketDirection::kInput;
    std::string schema_id;
    std::string type_id;
    std::optional<double> min;
    std::optional<double> max;
    std::string value_type;
    std::string schema_version;
    std::string role;
    std::string unit;
    std::vector<int> shape;
    std::vector<std::string> semantic_tags;
    bool required = false;
    std::string widget;
    std::vector<std::string> enum_values;
    std::string default_value;
    bool connectable = true;
    std::string group;
    std::string importance = "normal";
    std::string display_name;
    std::string description;
    std::string socket_kind = "data";
    std::string outcome_id;
    std::string outcome_class;
    bool terminal_allowed = false;
    std::string default_route;
    core::FieldPath path{};
    std::optional<nlohmann::json> default_data{};
};

struct BlueprintNodeTemplate {
    std::string node_template_id;
    std::string manifest_node_id;
    std::string display_name;
    std::string plugin_display_name;
    std::string plugin_id;
    std::string plugin_version;
    std::string abi_version;
    std::string package_execution_kind = "unknown";
    std::string category = "algorithm";
    std::string node_role = "algorithm";
    std::string activation_mode = "exec_action";
    std::string adapter_source_schema_id;
    std::string adapter_target_schema_id;
    bool adapter_lossless = false;
    bool adapter_deterministic = true;
    bool adapter_stateful = false;
    bool adapter_streaming = false;
    std::string language_node_kind;
    std::string flow_node_kind;
    std::string target_asset_id;
    std::string interface_method_id;
    std::vector<BlueprintSocketDescriptor> sockets;
};

struct AdapterRecommendation {
    std::string node_template_id;
    std::string plugin_id;
    std::string plugin_version;
    std::string manifest_node_id;
    std::string display_name;
    std::string source_schema_id;
    std::string target_schema_id;
    bool lossless = false;
    bool deterministic = true;
    bool stateful = false;
    bool streaming = false;
};

struct CreateValueControlRequest {
    std::string session_id;
    std::string target_node_id;
    std::string target_pin_id;
    std::string target_field;
    SocketValueKind control_kind = SocketValueKind::kAuto;
    std::string value_json;
    std::optional<core::FieldPath> target_path{};
    std::optional<nlohmann::json> value{};
};

struct CreateSocketSinkRequest {
    std::string session_id;
    std::string source_node_id;
    std::string source_pin_id;
    std::string source_field;
    SocketSinkKind sink_kind = SocketSinkKind::kSaveJson;
    std::filesystem::path path;
    std::optional<core::FieldPath> source_path{};
};

struct SessionSummary {
    std::string session_id;
    std::string graph_id;
    std::uint64_t graph_revision = 0;
    SessionLifecycle lifecycle = SessionLifecycle::kIdle;
    std::string active_run_id;
    std::filesystem::path last_snapshot_path;
};

struct ConnectionCandidate {
    std::string source_pin_id;
    std::string source_field;
    std::string target_pin_id;
    std::string target_field;
    std::string status;  // connected, ambiguous, occupied, or incompatible
    std::optional<core::FieldPath> source_path{};
    std::optional<core::FieldPath> target_path{};
};

struct GraphMutationResult {
    SessionSummary session;
    std::string created_node_id;
    std::string created_edge_id;
    std::string updated_node_id{};
    std::size_t affected_binding_count = 0;
    std::vector<ConnectionCandidate> connection_candidates;
    std::string graph_json;
    blueprint::Graph graph{};
};

struct RunOptions {
    std::string run_id;
    std::string workflow_name;
    std::filesystem::path cache_root;
    std::filesystem::path snapshot_path;
    std::filesystem::path report_path;
    std::filesystem::path trace_path;
    std::filesystem::path resume_snapshot_path;
    bool write_report = false;
    bool write_trace = false;
    std::optional<simulation::SimulationRunOptions> simulation_options;
    std::optional<debug::DebugSessionConfig> debug_config;
};

struct RunHandle {
    std::string session_id;
    std::string run_id;
};

struct EngineEvent {
    std::uint64_t sequence = 0;
    std::string run_id;
    std::string node_id;
    std::string type;
    std::string message;
    std::string outcome_id;
    std::string outcome_class;
    std::string route_kind;
    std::string target_node_id;
    std::string target_pin_id;
    bool failure_handled = false;
};

struct EngineEvents {
    std::vector<EngineEvent> events;
    std::uint64_t dropped_count = 0;
    std::uint64_t next_sequence = 0;
    bool exhausted = true;
};

struct EngineRunStatus {
    std::string session_id;
    std::string run_id;
    SessionLifecycle lifecycle = SessionLifecycle::kIdle;
    api::RunnerStage stage = api::RunnerStage::kNone;
    api::RunnerStatus status = api::RunnerStatus::kUnknown;
    runtime::ExecutionResult execution;
    std::filesystem::path snapshot_path;
    std::filesystem::path report_path;
    std::filesystem::path trace_path;
    std::optional<trace::TraceSummary> trace_summary;
    std::size_t event_count = 0;
    std::uint64_t dropped_event_count = 0;
    std::vector<diagnostics::Diagnostic> diagnostics;
    resource::ResourceLedgerSummary resources;
    std::optional<simulation::SimulationStatus> simulation;
    std::map<std::string, std::uint64_t> stage_timings_us;
    bool compile_cache_hit = false;

    [[nodiscard]] bool ok() const noexcept {
        return lifecycle == SessionLifecycle::kCompleted && status == api::RunnerStatus::kSucceeded;
    }
};

struct NodeTemplateReference {
    std::string plugin_id;
    std::string plugin_version;
    std::string manifest_node_id;
    std::string target_asset_id{};
};
struct CreateNodeFromTemplateRequest {
    std::string session_id;
    std::string template_id;
    double position_x = 0.0;
    double position_y = 0.0;
    std::string replace_node_id{};
    std::optional<std::uint64_t> expected_revision{};
    std::optional<NodeTemplateReference> template_reference{};
};

struct ConnectBlueprintSocketsRequest {
    std::string session_id;
    std::string source_node_id;
    std::string source_pin_id;
    std::string source_field;
    std::string target_node_id;
    std::string target_pin_id;
    std::string target_field;
    std::optional<core::FieldPath> source_path{};
    std::optional<core::FieldPath> target_path{};
};

struct ConnectExecSocketsRequest {
    std::string session_id;
    std::string source_node_id;
    std::string source_pin_id;
    std::string target_node_id;
    std::string target_pin_id;
};

struct CreateFlowNodeRequest {
    std::string session_id;
    blueprint::ControlNodeKind kind = blueprint::ControlNodeKind::kUnknown;
    double position_x = 0.0;
    double position_y = 0.0;
};

struct ConnectCompatibleFieldsRequest {
    std::string session_id;
    std::string source_node_id;
    std::string target_node_id;
    std::optional<std::uint64_t> expected_revision;
    std::vector<ConnectionCandidate> selected_connections;
};

struct UpdateNodeFieldValueRequest {
    std::string session_id;
    std::string node_id;
    std::string pin_id;
    std::string field_path;
    std::string value_json;
    std::optional<core::FieldPath> path{};
    std::optional<nlohmann::json> value{};
};

struct ProjectSummary {
    std::string project_id;
    std::string name;
    std::filesystem::path root;
    project::ProjectOpenMode mode = project::ProjectOpenMode::kReadOnly;
    std::uint64_t journal_sequence = 0;
    std::size_t active_asset_count = 0;
    std::size_t transactions_since_autosave = 0;
    bool autosave_healthy = true;
    std::string autosave_error;
};

struct EngineResourceStatus : resource::ResourceLedgerSummary {
    Status quiescence_status = Status::Ok();
};

struct InstalledSample {
    std::string plugin_id;
    std::string plugin_version;
    std::string graph_json;
    std::string payload_json;
    std::string blueprint_document_json;
    std::string sample_node_id = "sample_node";
    blueprint::BlueprintDocument document{};
    nlohmann::json payload = nlohmann::json::object();
};

struct LanguageProgramStatus {
    std::string run_id;
    std::string root_asset_id;
    std::string program_digest;
    std::size_t callable_count = 0;
    std::size_t interface_binding_count = 0;
};

struct CompositePackageInspection {
    std::string plugin_id;
    std::string plugin_version;
    std::string package_digest;
    std::string root_asset_id;
    std::string root_content_digest;
    std::string root_execution_digest;
    std::uint32_t max_call_depth = 64;
    std::vector<plugin::CompositeAssetSpec> assets;
    std::map<std::string, std::string> asset_documents;  // Legacy public JSON DTO only.
    std::map<std::string, project::BlueprintAsset> assets_by_id{};
    std::vector<plugin::CompositePublicPortBinding> public_bindings;
    std::vector<plugin::PluginDependencySpec> dependencies;
};

struct CompositeDependencyNode {
    std::string plugin_id;
    std::string plugin_version;
    std::string package_digest;
    std::string interface_hash;
    bool composite = false;
    std::vector<std::string> dependencies;
};

struct CompositeDependencyGraph {
    std::string root;
    std::vector<CompositeDependencyNode> nodes;
};

struct DeriveCompositeRequest {
    std::string project_id;
    std::string plugin_id;
    std::string plugin_version;
    std::filesystem::path relative_asset_root;
    std::string author = "studio";
};

struct CompositeDerivationResult {
    std::string source_plugin_id;
    std::string source_plugin_version;
    std::string source_package_digest;
    project::AssetId root_asset_id;
    std::vector<project::AssetId> asset_ids;
    project::TransactionResult transaction;
};

struct BuildCompositeRequest {
    std::string project_id;
    std::string source_plugin_id;
    std::string source_plugin_version;
    project::AssetId project_root_asset_id;
    std::string plugin_id;
    std::string plugin_version;
    std::string display_name;
    std::filesystem::path output_path;
    bool bundle_dependencies = false;
    std::vector<plugin::CompositePublicPortBinding> public_bindings;
};

struct CompositeBuildResult {
    std::filesystem::path package_path;
    std::string package_digest;
    plugin::ApkgValidationReport validation;
};

class OpenOceanEngine {
public:
    explicit OpenOceanEngine(EngineConfig config);
    ~OpenOceanEngine();

    OpenOceanEngine(const OpenOceanEngine&) = delete;
    OpenOceanEngine& operator=(const OpenOceanEngine&) = delete;
    OpenOceanEngine(OpenOceanEngine&&) = delete;
    OpenOceanEngine& operator=(OpenOceanEngine&&) = delete;

    [[nodiscard]] Result<SessionSummary> create_session(std::string session_id,
                                                        blueprint::Graph initial_graph = {});
    [[nodiscard]] Status close_session(const std::string& session_id);
    [[nodiscard]] std::vector<SessionSummary> list_sessions() const;

    [[nodiscard]] Result<ProjectSummary> create_project(const std::filesystem::path& root,
                                                        std::string name);
    [[nodiscard]] Result<ProjectSummary> open_project(
        const std::filesystem::path& root,
        project::ProjectOpenMode mode = project::ProjectOpenMode::kReadWrite);
    [[nodiscard]] Status close_project(const std::string& project_id);
    [[nodiscard]] Result<ProjectSummary> project_status(const std::string& project_id) const;
    [[nodiscard]] Result<std::vector<project::WorkingAssetSummary>> list_blueprint_assets(
        const std::string& project_id, bool include_deleted = false) const;
    [[nodiscard]] Result<project::BlueprintAsset> get_blueprint_asset(
        const std::string& project_id, const project::AssetId& asset_id) const;
    [[nodiscard]] Result<project::TransactionResult> create_blueprint_asset(
        const std::string& project_id, project::BlueprintAsset asset,
        std::filesystem::path relative_path, std::string author,
        std::optional<std::uint64_t> expected_sequence = std::nullopt);
    [[nodiscard]] Result<project::TransactionResult> rename_blueprint_asset(
        const std::string& project_id, const project::AssetId& asset_id, std::string display_name,
        std::filesystem::path relative_path, std::string author,
        std::optional<std::uint64_t> expected_revision = std::nullopt);
    [[nodiscard]] Result<project::TransactionResult> delete_blueprint_asset(
        const std::string& project_id, const project::AssetId& asset_id, std::string author,
        std::optional<std::uint64_t> expected_revision = std::nullopt);
    [[nodiscard]] Result<project::TransactionResult> restore_blueprint_asset(
        const std::string& project_id, const project::AssetId& asset_id, std::string author);
    [[nodiscard]] Result<project::TransactionResult> update_blueprint_language_contract(
        const std::string& project_id, const project::AssetId& asset_id,
        blueprint::BlueprintLanguageContract language, std::string author,
        std::optional<std::uint64_t> expected_revision = std::nullopt);
    [[nodiscard]] Result<project::TransactionResult> apply_blueprint_transaction(
        const std::string& project_id, project::BlueprintTransaction transaction);
    [[nodiscard]] Result<project::TransactionResult> undo_project_transaction(
        const std::string& project_id, std::string author);
    [[nodiscard]] Result<project::TransactionResult> redo_project_transaction(
        const std::string& project_id, std::string author);
    [[nodiscard]] Result<std::vector<project::TransactionRecord>> project_history(
        const std::string& project_id) const;
    [[nodiscard]] Status bind_session_to_asset(const std::string& session_id,
                                               const std::string& project_id,
                                               const project::AssetId& asset_id);
    [[nodiscard]] Status save_project_checkpoint(const std::string& project_id);
    [[nodiscard]] Result<project::RecoveryCandidate> autosave_blueprint_asset(
        const std::string& project_id, const project::AssetId& asset_id);
    [[nodiscard]] Result<std::vector<project::RecoveryCandidate>> project_recovery_candidates(
        const std::string& project_id) const;
    [[nodiscard]] Result<project::TransactionResult> recover_blueprint_asset(
        const std::string& project_id, const project::AssetId& candidate_id, std::string author);
    [[nodiscard]] Status discard_project_recovery_candidate(const std::string& project_id,
                                                            const project::AssetId& candidate_id);
    [[nodiscard]] Result<std::size_t> empty_project_trash(const std::string& project_id);
    [[nodiscard]] Result<project::BlueprintDiff> diff_blueprint_assets(
        const std::string& project_id, const project::AssetId& before,
        const project::AssetId& after) const;

    Status set_graph(const std::string& session_id, blueprint::Graph graph);
    Result<blueprint::Graph> export_graph(const std::string& session_id) const;
    Status set_blueprint_document(const std::string& session_id,
                                  blueprint::BlueprintDocument document);
    Result<blueprint::BlueprintDocument> export_blueprint_document(
        const std::string& session_id) const;
    [[nodiscard]] Status set_graph_json(const std::string& session_id, std::string_view graph_json);
    [[nodiscard]] Result<std::string> export_graph_json(const std::string& session_id) const;
    [[nodiscard]] Status set_blueprint_document_json(const std::string& session_id,
                                                     std::string_view document_json);
    [[nodiscard]] Result<std::string> export_blueprint_document_json(
        const std::string& session_id) const;
    [[nodiscard]] Status apply_graph_patch(const std::string& session_id, const GraphPatch& patch);
    [[nodiscard]] Status set_graph_execution_model(
        const std::string& session_id, blueprint::GraphExecutionModel model,
        std::optional<std::uint64_t> expected_revision = std::nullopt);
    [[nodiscard]] api::RunnerResult validate_graph(const std::string& session_id) const;
    [[nodiscard]] api::RunnerResult validate_blueprint_asset(const std::string& project_id,
                                                             const project::AssetId& asset_id);
    [[nodiscard]] Result<EngineRunStatus> run_blueprint_asset(const std::string& project_id,
                                                              const project::AssetId& asset_id,
                                                              RunOptions options = {});
    [[nodiscard]] Result<blueprint::FunctionSignature> inspect_function_signature(
        const std::string& project_id, const project::AssetId& asset_id) const;
    [[nodiscard]] Result<std::vector<blueprint::InterfaceBindingSpec>> list_interface_bindings(
        const std::string& project_id, const project::AssetId& asset_id) const;
    [[nodiscard]] Result<LanguageProgramStatus> language_program_status(
        const std::string& run_id) const;
    [[nodiscard]] Result<std::vector<BlueprintNodeTemplate>> list_blueprint_node_templates() const;
    [[nodiscard]] Result<std::vector<BlueprintNodeTemplate>> list_blueprint_node_templates(
        const std::string& project_id) const;
    [[nodiscard]] Result<std::vector<AdapterRecommendation>> recommend_adapters(
        const std::string& source_schema_id, const std::string& target_schema_id) const;
    [[nodiscard]] Result<GraphMutationResult> create_value_control_for_socket(
        const CreateValueControlRequest& request);
    [[nodiscard]] Result<GraphMutationResult> create_sink_for_socket(
        const CreateSocketSinkRequest& request);
    [[nodiscard]] Result<GraphMutationResult> create_node_from_template(
        const CreateNodeFromTemplateRequest& request);
    [[nodiscard]] Result<GraphMutationResult> connect_blueprint_sockets(
        const ConnectBlueprintSocketsRequest& request);
    [[nodiscard]] Result<GraphMutationResult> create_flow_node(
        const CreateFlowNodeRequest& request);
    [[nodiscard]] Result<GraphMutationResult> connect_exec_sockets(
        const ConnectExecSocketsRequest& request);
    [[nodiscard]] Result<GraphMutationResult> connect_compatible_fields(
        const ConnectCompatibleFieldsRequest& request);
    [[nodiscard]] Result<GraphMutationResult> update_node_field_value(
        const UpdateNodeFieldValueRequest& request);
    [[nodiscard]] Result<GraphMutationResult> remove_blueprint_connection(
        const std::string& session_id, const std::string& edge_id);

    [[nodiscard]] Result<plugin::InstalledPluginPackage> install_plugin(
        const std::filesystem::path& apkg_root,
        plugin::PluginInstallMode mode = plugin::PluginInstallMode::kRejectExisting);
    [[nodiscard]] Result<plugin::RemovedPluginPackage> uninstall_plugin(
        const std::string& plugin_id, const std::string& plugin_version);
    [[nodiscard]] Result<std::vector<plugin::PluginStoreEntry>> list_plugins() const;
    [[nodiscard]] Result<plugin::ApkgPackage> inspect_plugin(
        const std::filesystem::path& apkg_root) const;
    [[nodiscard]] Result<plugin::ResolvedPluginRuntime> resolve_plugin_runtime(
        const std::string& plugin_id, const std::string& plugin_version = {});
    [[nodiscard]] Result<CompositePackageInspection> inspect_composite_package(
        const std::string& plugin_id, const std::string& plugin_version = {}) const;
    [[nodiscard]] Result<CompositeDependencyGraph> resolve_package_dependency_graph(
        const std::string& plugin_id, const std::string& plugin_version = {}) const;
    [[nodiscard]] Result<CompositeDerivationResult> derive_composite_to_project(
        DeriveCompositeRequest request);
    [[nodiscard]] Result<CompositeBuildResult> build_composite_package(
        BuildCompositeRequest request);
    [[nodiscard]] plugin::ApkgValidationReport validate_composite_package(
        const std::filesystem::path& package_path,
        plugin::ApkgValidationProfile profile = plugin::ApkgValidationProfile::kStatic) const;
    [[nodiscard]] Result<InstalledSample> load_installed_sample(
        const std::string& plugin_id, const std::string& plugin_version = {}) const;

    [[nodiscard]] Result<RunHandle> start_run(const std::string& session_id,
                                              RunOptions options = {});
    [[nodiscard]] Result<RunHandle> start_debug_run(const std::string& session_id,
                                                    debug::DebugSessionConfig config,
                                                    RunOptions options = {});
    [[nodiscard]] Result<EngineRunStatus> run_blocking(const std::string& session_id,
                                                       RunOptions options = {});
    [[nodiscard]] Result<RunHandle> resume_run(const std::string& session_id,
                                               RunOptions options = {});
    [[nodiscard]] Status request_pause(const std::string& run_id, std::string reason = {});
    [[nodiscard]] Status request_cancel(const std::string& run_id);
    /// Close admission and request cancellation before the host drains command threads.
    [[nodiscard]] Status request_shutdown();
    [[nodiscard]] Result<debug::DebugSessionStatus> debug_status(
        const std::string& debug_session_id) const;
    [[nodiscard]] Status set_debug_breakpoints(const std::string& debug_session_id,
                                               std::vector<debug::DebugBreakpoint> breakpoints);
    [[nodiscard]] Status set_debug_watches(const std::string& debug_session_id,
                                           std::vector<debug::DebugWatch> watches);
    [[nodiscard]] Status debug_continue(const std::string& debug_session_id);
    [[nodiscard]] Status debug_step_into(const std::string& debug_session_id);
    [[nodiscard]] Status debug_step_over(const std::string& debug_session_id);
    [[nodiscard]] Status debug_step_event(const std::string& debug_session_id);
    [[nodiscard]] Result<std::vector<debug::DebugCallFrame>> debug_call_stack(
        const std::string& debug_session_id) const;
    [[nodiscard]] Result<std::vector<debug::DebugWatchValue>> debug_watch_values(
        const std::string& debug_session_id) const;
    [[nodiscard]] Status close_debug_session(const std::string& debug_session_id);
    [[nodiscard]] Status submit_external_event(const std::string& run_id,
                                               simulation::SimulationEvent event);
    [[nodiscard]] Status close_external_event_input(const std::string& run_id);
    [[nodiscard]] Result<simulation::SimulationStatus> simulation_status(
        const std::string& run_id) const;
    [[nodiscard]] Result<EngineRunStatus> run_status(const std::string& run_id) const;
    [[nodiscard]] EngineResourceStatus resource_status() const;
    [[nodiscard]] nlohmann::json performance_policy() const;
    [[nodiscard]] Result<nlohmann::json> plugin_catalog(bool refresh = false);
    [[nodiscard]] nlohmann::json faults() const;
    [[nodiscard]] Status retry_run_faults(const std::string& run_id);
    [[nodiscard]] Result<nlohmann::json> plugin_editor_description(std::string_view id,
                                                                   std::string_view version) const;
    [[nodiscard]] Result<EngineEvents> events_since(const std::string& run_id,
                                                    std::uint64_t sequence,
                                                    std::size_t limit = 500) const;
    [[nodiscard]] Result<trace::TraceSummary> trace_summary(const std::string& run_id) const;
    [[nodiscard]] Result<trace::TraceEventPage> trace_events(
        const std::string& run_id, const trace::TraceEventQuery& query = {}) const;
    [[nodiscard]] Status build_report(const std::filesystem::path& snapshot_path,
                                      const std::filesystem::path& report_path) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace openocean::app
