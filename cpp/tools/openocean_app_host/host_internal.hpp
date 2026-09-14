#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "openocean/app/control_contract.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/base/status.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/contracts/field_binding.hpp"
#include "openocean/diagnostics/severity.hpp"
#include "openocean/version.hpp"

namespace openocean::app_host {
using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;
inline constexpr std::uintmax_t kMaxScenarioBytes = 32ULL * 1024ULL * 1024ULL;

enum class CommandKind {
    kApplyBlueprintTransaction,
    kApplyGraphPatch,
    kAutosaveBlueprintAsset,
    kBindSessionToAsset,
    kBuildCompositePackage,
    kBuildReport,
    kCloseDebugSession,
    kCloseExternalEventInput,
    kCloseProject,
    kCloseSession,
    kConnectBlueprintSockets,
    kConnectCompatibleFields,
    kConnectExecSockets,
    kCreateBlueprintAsset,
    kCreateFlowNode,
    kCreateNodeFromTemplate,
    kCreateProject,
    kCreateSession,
    kCreateSinkForSocket,
    kCreateValueControlForSocket,
    kDebugCallStack,
    kDebugContinue,
    kDebugStatus,
    kDebugStepEvent,
    kDebugStepInto,
    kDebugStepOver,
    kDebugWatchValues,
    kDeleteBlueprintAsset,
    kDeriveCompositeToProject,
    kDiffBlueprintAssets,
    kDiscardProjectRecoveryCandidate,
    kEmptyProjectTrash,
    kEventsSince,
    kExportBlueprintDocumentJson,
    kExportGraphJson,
    kGetBlueprintAsset,
    kInspectCompositePackage,
    kInspectFunctionSignature,
    kInstallPlugin,
    kLanguageProgramStatus,
    kListBlueprintAssets,
    kListBlueprintNodeTemplates,
    kListControlCommands,
    kListInterfaceBindings,
    kListSessions,
    kLoadInstalledSample,
    kOpenProject,
    kProbe,
    kProjectHistory,
    kProjectRecoveryCandidates,
    kProjectStatus,
    kRecommendAdapters,
    kRecoverBlueprintAsset,
    kRedoProjectTransaction,
    kRemoveBlueprintConnection,
    kRenameBlueprintAsset,
    kRequestCancel,
    kRequestPause,
    kResolvePackageDependencyGraph,
    kResourceStatus,
    kRestoreBlueprintAsset,
    kResumeRun,
    kRunBlocking,
    kRunBlueprintAsset,
    kRunStatus,
    kSaveProjectCheckpoint,
    kSetBlueprintDocumentJson,
    kSetDebugBreakpoints,
    kSetDebugWatches,
    kSetGraphExecutionModel,
    kSetGraphJson,
    kSimulationStatus,
    kStartDebugRun,
    kStartRun,
    kSubmitExternalEvent,
    kTraceEvents,
    kTraceSummary,
    kUndoProjectTransaction,
    kUninstallPlugin,
    kUpdateBlueprintLanguageContract,
    kUpdateNodeFieldValue,
    kUpdateNodePluginReference,
    kValidateBlueprintAsset,
    kValidateCompositePackage,
    kValidateGraph,
};
[[nodiscard]] Result<CommandKind> parse_command_kind(std::string_view text);

struct ProbeOptions {
    fs::path workspace_root;
    fs::path plugin_store_root;
};

struct ScenarioOptions {
    fs::path scenario_path;
    fs::path workspace_root;
    fs::path plugin_store_root;
    fs::path output_path;
};

struct InteractiveOptions {
    fs::path workspace_root;
    fs::path plugin_store_root;
};

void print_usage(std::ostream& out);
[[nodiscard]] openocean::Status host_status(openocean::ErrorCode code, std::string message,
                                            std::string field_path, std::string suggestion);
[[nodiscard]] Json status_json(const openocean::Status& status);
[[nodiscard]] Json diagnostic_json(const openocean::diagnostics::Diagnostic& diagnostic);
[[nodiscard]] Json runner_result_json(const openocean::api::RunnerResult& result);
[[nodiscard]] Json run_status_json(const openocean::app::EngineRunStatus& status);
[[nodiscard]] Json resource_observation_json(const openocean::resource::ResourceObservation& value);
[[nodiscard]] Json resource_status_json(const openocean::app::EngineResourceStatus& status);
[[nodiscard]] Json run_handle_json(const openocean::app::RunHandle& handle);
[[nodiscard]] Json event_json(const openocean::app::EngineEvent& event);
[[nodiscard]] Json control_command_json(const openocean::app::AppControlCommandDescriptor& command);
[[nodiscard]] openocean::app::EngineConfig engine_config(const fs::path& workspace_root,
                                                         const fs::path& plugin_store_root);
[[nodiscard]] fs::path resolve_path(const fs::path& workspace_root, const Json& object,
                                    std::string_view key);
[[nodiscard]] openocean::Result<std::string> read_text_limited(const fs::path& path,
                                                               std::string field_path);
[[nodiscard]] openocean::Status ensure_output_parent(const fs::path& path);
[[nodiscard]] openocean::Status write_text(const fs::path& path, const std::string& text);
// Wire-only compatibility decoding. Internal handlers receive values and path objects.
[[nodiscard]] openocean::Result<Json> structured_field(const Json& object, std::string_view key,
                                                       std::string_view legacy_key);
[[nodiscard]] openocean::Result<openocean::core::FieldPath> field_path_value(
    const Json& object, std::string_view key, std::string_view legacy_key);
[[nodiscard]] openocean::app::RunOptions run_options_from_command(const fs::path& workspace_root,
                                                                  const Json& command);
[[nodiscard]] Json trace_summary_json(const openocean::trace::TraceSummary& summary);
[[nodiscard]] Json trace_event_json(const openocean::trace::TraceEvent& event);
[[nodiscard]] std::optional<openocean::trace::TraceChannel> trace_channel(std::string_view value);
[[nodiscard]] openocean::debug::DebugBreakpoint parse_debug_breakpoint(const Json& value);
[[nodiscard]] openocean::debug::DebugWatch parse_debug_watch(const Json& value);
[[nodiscard]] openocean::debug::DebugSessionConfig parse_debug_config(const Json& command);
[[nodiscard]] Json debug_status_json(const openocean::debug::DebugSessionStatus& value);
[[nodiscard]] openocean::Result<openocean::app::GraphPatch> parse_graph_patch(const Json& command);
bool parse_probe_args(int argc, const char* const* argv, ProbeOptions& options, std::string& error);
bool parse_scenario_args(int argc, const char* const* argv, ScenarioOptions& options,
                         std::string& error);
bool parse_interactive_args(int argc, const char* const* argv, InteractiveOptions& options,
                            std::string& error);
[[nodiscard]] Json session_json(const openocean::app::SessionSummary& session);
[[nodiscard]] Json plugin_entry_json(const openocean::plugin::PluginStoreEntry& entry);
[[nodiscard]] Json socket_json(const openocean::app::BlueprintSocketDescriptor& socket);
[[nodiscard]] Json control_contract_json();
[[nodiscard]] Json node_template_json(const openocean::app::BlueprintNodeTemplate& templ);
[[nodiscard]] Json adapter_recommendation_json(const openocean::app::AdapterRecommendation& item);
[[nodiscard]] Json graph_mutation_json(const openocean::app::GraphMutationResult& result);
int probe(const ProbeOptions& options);
[[nodiscard]] Json command_failure(const std::string& command, const openocean::Status& status);
[[nodiscard]] Json command_success(std::string command);
[[nodiscard]] Json interactive_failure(std::string id, std::string command,
                                       const openocean::Status& status);
[[nodiscard]] Json interactive_success(std::string id, std::string command,
                                       Json result = Json::object());
[[nodiscard]] Json interactive_response(std::string id, const std::string& command,
                                        Json command_result);
[[nodiscard]] openocean::Status command_field_missing(const std::string& command,
                                                      const std::string& field);
[[nodiscard]] Json project_summary_json(const openocean::app::ProjectSummary& summary);
[[nodiscard]] Json asset_summary_json(const openocean::project::WorkingAssetSummary& summary);
[[nodiscard]] Json transaction_result_json(const openocean::project::TransactionResult& result);
[[nodiscard]] Json transaction_record_json(const openocean::project::TransactionRecord& record);
[[nodiscard]] Json composite_asset_json(const openocean::plugin::CompositeAssetSpec& asset);
[[nodiscard]] Json composite_binding_json(
    const openocean::plugin::CompositePublicPortBinding& binding);
[[nodiscard]] Json dependency_json(const openocean::plugin::PluginDependencySpec& dependency);
[[nodiscard]] Json composite_inspection_json(
    const openocean::app::CompositePackageInspection& inspection);
[[nodiscard]] Json dependency_graph_json(const openocean::app::CompositeDependencyGraph& graph);
[[nodiscard]] openocean::Result<std::vector<openocean::plugin::CompositePublicPortBinding>>
parse_composite_bindings(const Json& command);
[[nodiscard]] openocean::Result<openocean::project::BlueprintTransaction>
parse_blueprint_transaction(const Json& command);
[[nodiscard]] std::optional<Json> execute_command(openocean::app::OpenOceanEngine& engine,
                                                  const fs::path& workspace_root,
                                                  const Json& command);
int run_scenario(const ScenarioOptions& options);
int run_interactive(const InteractiveOptions& options);
std::optional<Json> session_commands(openocean::app::OpenOceanEngine& engine,
                                     const fs::path& workspace_root, const Json& command,
                                     CommandKind kind);
std::optional<Json> project_commands(openocean::app::OpenOceanEngine& engine,
                                     const fs::path& workspace_root, const Json& command,
                                     CommandKind kind);
std::optional<Json> graph_commands(openocean::app::OpenOceanEngine& engine,
                                   const fs::path& workspace_root, const Json& command,
                                   CommandKind kind);
std::optional<Json> run_commands(openocean::app::OpenOceanEngine& engine,
                                 const fs::path& workspace_root, const Json& command,
                                 CommandKind kind);
}  // namespace openocean::app_host
