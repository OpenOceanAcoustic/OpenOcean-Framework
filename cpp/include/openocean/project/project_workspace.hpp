#pragma once
/// @file project_workspace.hpp
/// @brief Durable Blueprint authoring transactions and persistent Undo/Redo.

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "openocean/blueprint/patch.hpp"
#include "openocean/project/project_store.hpp"

namespace openocean::project {

enum class AssetCommandKind : std::uint8_t {
    kCreate = 0,
    kApplyGraphPatch,
    kReplaceDocument,
    kRename,
    kDelete,
    kRestore,
    kSetMetadata,
};

struct AssetCommand {
    AssetCommandKind kind = AssetCommandKind::kApplyGraphPatch;
    AssetId asset_id;
    std::optional<std::uint64_t> expected_revision;
    std::filesystem::path relative_path;
    std::string display_name;
    std::optional<BlueprintAsset> asset;
    blueprint::GraphPatch patch;
};

enum class TransactionRelation : std::uint8_t {
    kNormal = 0,
    kUndo,
    kRedo,
    kRecovery,
};

struct BlueprintTransaction {
    AssetId transaction_id;
    std::string author;
    std::optional<std::uint64_t> expected_sequence;
    std::vector<AssetCommand> commands;
};

struct TransactionRecord {
    AssetId transaction_id;
    std::uint64_t sequence = 0;
    std::string author;
    std::int64_t timestamp_utc_ms = 0;
    TransactionRelation relation = TransactionRelation::kNormal;
    std::optional<AssetId> target_transaction_id;
    std::string previous_hash;
    std::string record_hash;
    std::vector<AssetId> affected_assets;
};

struct TransactionResult {
    AssetId transaction_id;
    std::uint64_t sequence = 0;
    std::string record_hash;
    std::vector<AssetId> affected_assets;
};

struct UndoRedoState {
    std::size_t undo_count = 0;
    std::size_t redo_count = 0;
    std::optional<AssetId> next_undo;
    std::optional<AssetId> next_redo;
};

struct RecoveryCandidate {
    AssetId candidate_id;
    AssetId asset_id;
    std::uint64_t sequence = 0;
    std::string transaction_hash;
    std::filesystem::path path;
};

struct WorkingAssetSummary {
    AssetId asset_id;
    std::string asset_type;
    std::string relative_path;
    std::string display_name;
    std::uint64_t revision = 0;
    std::string content_digest;
    bool deleted = false;
};

class ProjectWorkspace {
public:
    ~ProjectWorkspace();
    ProjectWorkspace(ProjectWorkspace&&) noexcept;
    ProjectWorkspace& operator=(ProjectWorkspace&&) noexcept;
    ProjectWorkspace(const ProjectWorkspace&) = delete;
    ProjectWorkspace& operator=(const ProjectWorkspace&) = delete;

    [[nodiscard]] static Result<ProjectWorkspace> open(ProjectStore store);
    // Recover and validate the authoritative snapshot before exposing the workspace.
    [[nodiscard]] static Result<ProjectWorkspace> open(const std::filesystem::path& root,
                                                       ProjectOpenMode mode);

    // Application injects the same semantic edit validator used by the compiler.
    // It runs before any journal write, including undo/redo/recovery commits.
    using AssetValidator = std::function<Status(const BlueprintAsset&)>;
    void set_asset_validator(AssetValidator validator);
    [[nodiscard]] Result<TransactionResult> apply(BlueprintTransaction transaction);
    [[nodiscard]] Result<TransactionResult> undo(std::string author);
    [[nodiscard]] Result<TransactionResult> redo(std::string author);
    [[nodiscard]] Status save_checkpoint();
    [[nodiscard]] Result<RecoveryCandidate> autosave(const AssetId& asset_id);
    [[nodiscard]] Result<std::vector<RecoveryCandidate>> recovery_candidates() const;
    [[nodiscard]] Result<TransactionResult> recover(const AssetId& candidate_id,
                                                    std::string author);
    [[nodiscard]] Status discard_recovery_candidate(const AssetId& candidate_id);
    [[nodiscard]] Result<std::size_t> empty_trash();
    [[nodiscard]] Result<BlueprintAsset> load_working_asset(const AssetId& asset_id) const;
    [[nodiscard]] Result<AssetRegistry> working_registry() const;
    [[nodiscard]] std::vector<WorkingAssetSummary> list_working_assets(
        bool include_deleted = false) const;
    [[nodiscard]] std::vector<TransactionRecord> history() const;
    [[nodiscard]] UndoRedoState undo_redo_state() const;
    [[nodiscard]] std::uint64_t sequence() const noexcept;
    [[nodiscard]] ProjectStore& store() noexcept;
    [[nodiscard]] const ProjectStore& store() const noexcept;

private:
    struct Impl;
    explicit ProjectWorkspace(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

}  // namespace openocean::project
