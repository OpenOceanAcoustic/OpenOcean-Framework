#pragma once
#include "catalog.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "project_types.hpp"
#include "run_resources.hpp"
#include "run_types.hpp"
#include "session_types.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
class RunPreparation;
class SessionService;
class GraphEditor;
class RunService;
class PluginService;
class ObservationService;
class ProjectService {
public:
    ProjectService(const EngineConfig& config_input, std::mutex& mutex_input,
                   SessionService& sessions_input, RunPreparation& preparation_input)
        : config(config_input),
          mutex(mutex_input),
          sessions(sessions_input),
          preparation(preparation_input) {}
    Result<ProjectSummary> create_project(const fs::path& root, std::string name);
    Result<ProjectSummary> open_project(const fs::path& root, project::ProjectOpenMode mode);
    Status close_project(const std::string& project_id);
    Result<ProjectSummary> project_status(const std::string& project_id) const;
    Result<std::vector<project::WorkingAssetSummary>> list_blueprint_assets(
        const std::string& project_id, bool include_deleted) const;
    Result<project::BlueprintAsset> get_blueprint_asset(const std::string& project_id,
                                                        const project::AssetId& asset_id) const;
    Result<project::TransactionResult> create_blueprint_asset(
        const std::string& project_id, project::BlueprintAsset asset, fs::path relative_path,
        std::string author, std::optional<std::uint64_t> expected_sequence);
    Result<project::TransactionResult> rename_blueprint_asset(
        const std::string& project_id, const project::AssetId& asset_id, std::string display_name,
        fs::path relative_path, std::string author, std::optional<std::uint64_t> expected_revision);
    Result<project::TransactionResult> delete_blueprint_asset(
        const std::string& project_id, const project::AssetId& asset_id, std::string author,
        std::optional<std::uint64_t> expected_revision);
    Result<project::TransactionResult> restore_blueprint_asset(const std::string& project_id,
                                                               const project::AssetId& asset_id,
                                                               std::string author);
    Result<project::TransactionResult> update_blueprint_language_contract(
        const std::string& project_id, const project::AssetId& asset_id,
        blueprint::BlueprintLanguageContract language, std::string author,
        std::optional<std::uint64_t> expected_revision);
    Result<project::TransactionResult> apply_blueprint_transaction(
        const std::string& project_id, project::BlueprintTransaction transaction);
    Result<project::TransactionResult> undo_project_transaction(const std::string& project_id,
                                                                std::string author);
    Result<project::TransactionResult> redo_project_transaction(const std::string& project_id,
                                                                std::string author);
    Result<std::vector<project::TransactionRecord>> project_history(
        const std::string& project_id) const;
    Status bind_session_to_asset(const std::string& session_id, const std::string& project_id,
                                 const project::AssetId& asset_id);
    Status save_project_checkpoint(const std::string& project_id);
    Result<project::RecoveryCandidate> autosave_blueprint_asset(const std::string& project_id,
                                                                const project::AssetId& asset_id);
    Result<std::vector<project::RecoveryCandidate>> project_recovery_candidates(
        const std::string& project_id) const;
    Result<project::TransactionResult> recover_blueprint_asset(const std::string& project_id,
                                                               const project::AssetId& candidate_id,
                                                               std::string author);
    Status discard_project_recovery_candidate(const std::string& project_id,
                                              const project::AssetId& candidate_id);
    Result<std::size_t> empty_project_trash(const std::string& project_id);
    Result<project::BlueprintDiff> diff_blueprint_assets(const std::string& project_id,
                                                         const project::AssetId& before,
                                                         const project::AssetId& after) const;
    Result<blueprint::FunctionSignature> inspect_function_signature(
        const std::string& project_id, const project::AssetId& asset_id) const;
    Result<std::vector<blueprint::InterfaceBindingSpec>> list_interface_bindings(
        const std::string& project_id, const project::AssetId& asset_id) const;
    void maybe_autosave_locked(ProjectHandle& handle,
                               const std::vector<project::AssetId>& affected_assets);

private:
    const EngineConfig& config;
    std::mutex& mutex;
    SessionService& sessions;
    RunPreparation& preparation;
    std::unordered_map<std::string, std::shared_ptr<ProjectHandle>> entries;
    friend class GraphEditor;
    friend class PluginService;
    friend class RunService;
};

}  // namespace openocean::app::engine
