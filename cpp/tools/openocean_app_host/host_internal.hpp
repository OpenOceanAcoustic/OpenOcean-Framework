#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>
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
    kPerformancePolicy,
    kPluginEditorDescription,
    kPluginCatalog,
    kFaults,
    kRetryRunFaults,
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
    kRunStatusLight,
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

// Closed AppHost request envelope. JSON is retained only for declared structured
// documents, graph operations and plugin-owned payload values. Scalar fields and
// paths are decoded once before domain handlers receive this object.
class CommandRequest {
public:
    using Scalar = std::variant<std::string, bool, std::uint64_t, std::int64_t, double>;
    CommandKind kind;
    [[nodiscard]] static Result<CommandRequest> decode(const Json& wire, CommandKind kind);
    [[nodiscard]] bool contains(std::string_view key) const {
        const std::string name(key);
        return scalars.contains(name) || structured.contains(name) || paths.contains(name) ||
               (name == "template" && selected_template.has_value());
    }
    [[nodiscard]] const Json& at(std::string_view key) const {
        return structured.at(std::string(key));
    }
    [[nodiscard]] const Json& operator[](std::string_view key) const { return at(key); }
    template <class T>
    [[nodiscard]] T value(std::string_view key, T fallback) const {
        const std::string name(key);
        if constexpr (std::is_same_v<T, Json>) {
            const auto found = structured.find(name);
            return found == structured.end() ? std::move(fallback) : found->second;
        } else {
            const auto found = scalars.find(name);
            if (found == scalars.end()) return fallback;
            if constexpr (std::is_integral_v<T> && !std::is_same_v<T, bool>) {
                if (const auto* number = std::get_if<std::uint64_t>(&found->second)) {
                    if (*number > static_cast<std::uint64_t>(std::numeric_limits<T>::max()))
                        throw std::out_of_range("integer request field exceeds its declared range");
                    return static_cast<T>(*number);
                }
                const auto number = std::get<std::int64_t>(found->second);
                if constexpr (std::is_unsigned_v<T>) {
                    if (number < 0 ||
                        static_cast<std::uint64_t>(number) > std::numeric_limits<T>::max())
                        throw std::out_of_range(
                            "unsigned request field exceeds its declared range");
                } else if (number < std::numeric_limits<T>::min() ||
                           number > std::numeric_limits<T>::max())
                    throw std::out_of_range("integer request field exceeds its declared range");
                return static_cast<T>(number);
            } else
                return std::get<T>(found->second);
        }
    }
    [[nodiscard]] const std::optional<app::NodeTemplateReference>& template_reference() const {
        return selected_template;
    }
    [[nodiscard]] core::FieldPath path(std::string_view key) const {
        const auto found = paths.find(std::string(key));
        return found == paths.end() ? core::FieldPath{} : found->second;
    }

private:
    std::optional<app::NodeTemplateReference> selected_template;
    std::map<std::string, Scalar> scalars;
    std::map<std::string, Json> structured;
    std::map<std::string, core::FieldPath> paths;
};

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
[[nodiscard]] Result<Json> structured_field(const CommandRequest& object, std::string_view key,
                                            std::string_view legacy_key);
[[nodiscard]] Result<core::FieldPath> field_path_value(const CommandRequest& object,
                                                       std::string_view key,
                                                       std::string_view legacy_key);
[[nodiscard]] fs::path resolve_path(const fs::path& workspace_root, const CommandRequest& object,
                                    std::string_view key);
[[nodiscard]] openocean::app::RunOptions run_options_from_command(const fs::path& workspace_root,
                                                                  const CommandRequest& command);
[[nodiscard]] Json trace_summary_json(const openocean::trace::TraceSummary& summary);
[[nodiscard]] Json trace_event_json(const openocean::trace::TraceEvent& event);
[[nodiscard]] std::optional<openocean::trace::TraceChannel> trace_channel(std::string_view value);
[[nodiscard]] openocean::debug::DebugBreakpoint parse_debug_breakpoint(const Json& value);
[[nodiscard]] openocean::debug::DebugWatch parse_debug_watch(const Json& value);
[[nodiscard]] openocean::debug::DebugSessionConfig parse_debug_config(
    const CommandRequest& command);
[[nodiscard]] Json debug_status_json(const openocean::debug::DebugSessionStatus& value);
[[nodiscard]] openocean::Result<openocean::app::GraphPatch> parse_graph_patch(
    const CommandRequest& command);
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
parse_composite_bindings(const CommandRequest& command);
[[nodiscard]] openocean::Result<openocean::project::BlueprintTransaction>
parse_blueprint_transaction(const CommandRequest& command);
[[nodiscard]] std::optional<Json> execute_command(openocean::app::OpenOceanEngine& engine,
                                                  const fs::path& workspace_root,
                                                  const Json& command);
int run_scenario(const ScenarioOptions& options);
int run_interactive(const InteractiveOptions& options);
std::optional<Json> session_commands(openocean::app::OpenOceanEngine& engine,
                                     const fs::path& workspace_root, const CommandRequest& command,
                                     CommandKind kind);
std::optional<Json> project_commands(openocean::app::OpenOceanEngine& engine,
                                     const fs::path& workspace_root, const CommandRequest& command,
                                     CommandKind kind);
std::optional<Json> graph_commands(openocean::app::OpenOceanEngine& engine,
                                   const fs::path& workspace_root, const CommandRequest& command,
                                   CommandKind kind);
std::optional<Json> run_commands(openocean::app::OpenOceanEngine& engine,
                                 const fs::path& workspace_root, const CommandRequest& command,
                                 CommandKind kind);
}  // namespace openocean::app_host
