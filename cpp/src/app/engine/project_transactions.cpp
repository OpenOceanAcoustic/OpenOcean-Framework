#include "openocean/app/openocean_engine.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "../composite_package_service.hpp"
#include "openocean/command/command_runtime.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/nodes/builtin_nodes.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/process/protocol_worker_runtime.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"

#include "diagnostics.hpp"
#include "snapshot.hpp"
#include "document.hpp"
#include "catalog.hpp"
#include "resources.hpp"
#include "templates.hpp"
#include "bindings.hpp"
#include "sessions.hpp"
#include "projects.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<project::TransactionResult> ProjectService::create_blueprint_asset(
    const std::string& project_id, project::BlueprintAsset asset, fs::path relative_path,
    std::string author, std::optional<std::uint64_t> expected_sequence) {
    auto transaction_id = project::AssetId::generate();
    if (!transaction_id.ok()) {
        return Result<project::TransactionResult>::Error(transaction_id.status());
    }
    project::BlueprintTransaction transaction;
    transaction.transaction_id = std::move(transaction_id).value();
    transaction.author = std::move(author);
    transaction.expected_sequence = expected_sequence;
    project::AssetCommand command;
    command.kind = project::AssetCommandKind::kCreate;
    command.asset_id = asset.asset_id;
    command.relative_path = std::move(relative_path);
    command.asset = std::move(asset);
    transaction.commands.push_back(std::move(command));
    return apply_blueprint_transaction(project_id, std::move(transaction));
}

Result<project::TransactionResult> ProjectService::rename_blueprint_asset(
    const std::string& project_id, const project::AssetId& asset_id, std::string display_name,
    fs::path relative_path, std::string author, std::optional<std::uint64_t> expected_revision) {
    auto transaction_id = project::AssetId::generate();
    if (!transaction_id.ok()) {
        return Result<project::TransactionResult>::Error(transaction_id.status());
    }
    project::BlueprintTransaction transaction;
    transaction.transaction_id = std::move(transaction_id).value();
    transaction.author = std::move(author);
    project::AssetCommand command;
    command.kind = project::AssetCommandKind::kRename;
    command.asset_id = asset_id;
    command.expected_revision = expected_revision;
    command.display_name = std::move(display_name);
    command.relative_path = std::move(relative_path);
    transaction.commands.push_back(std::move(command));
    return apply_blueprint_transaction(project_id, std::move(transaction));
}

Result<project::TransactionResult> ProjectService::delete_blueprint_asset(
    const std::string& project_id, const project::AssetId& asset_id, std::string author,
    std::optional<std::uint64_t> expected_revision) {
    auto transaction_id = project::AssetId::generate();
    if (!transaction_id.ok()) {
        return Result<project::TransactionResult>::Error(transaction_id.status());
    }
    project::BlueprintTransaction transaction;
    transaction.transaction_id = std::move(transaction_id).value();
    transaction.author = std::move(author);
    project::AssetCommand command;
    command.kind = project::AssetCommandKind::kDelete;
    command.asset_id = asset_id;
    command.expected_revision = expected_revision;
    transaction.commands.push_back(std::move(command));
    return apply_blueprint_transaction(project_id, std::move(transaction));
}

Result<project::TransactionResult> ProjectService::restore_blueprint_asset(
    const std::string& project_id, const project::AssetId& asset_id, std::string author) {
    auto transaction_id = project::AssetId::generate();
    if (!transaction_id.ok()) {
        return Result<project::TransactionResult>::Error(transaction_id.status());
    }
    project::BlueprintTransaction transaction;
    transaction.transaction_id = std::move(transaction_id).value();
    transaction.author = std::move(author);
    project::AssetCommand command;
    command.kind = project::AssetCommandKind::kRestore;
    command.asset_id = asset_id;
    transaction.commands.push_back(std::move(command));
    return apply_blueprint_transaction(project_id, std::move(transaction));
}

Result<project::TransactionResult> ProjectService::update_blueprint_language_contract(
    const std::string& project_id, const project::AssetId& asset_id,
    blueprint::BlueprintLanguageContract language, std::string author,
    std::optional<std::uint64_t> expected_revision) {
    auto asset = get_blueprint_asset(project_id, asset_id);
    if (!asset.ok()) return Result<project::TransactionResult>::Error(asset.status());
    asset.value().language = std::move(language);
    auto valid = asset.value().validate();
    if (!valid.ok()) return Result<project::TransactionResult>::Error(valid);
    auto transaction_id = project::AssetId::generate();
    if (!transaction_id.ok()) {
        return Result<project::TransactionResult>::Error(transaction_id.status());
    }
    project::BlueprintTransaction transaction;
    transaction.transaction_id = std::move(transaction_id).value();
    transaction.author = std::move(author);
    project::AssetCommand command;
    command.kind = project::AssetCommandKind::kReplaceDocument;
    command.asset_id = asset_id;
    command.expected_revision = expected_revision;
    command.asset = std::move(asset).value();
    transaction.commands.push_back(std::move(command));
    return apply_blueprint_transaction(project_id, std::move(transaction));
}

Result<project::TransactionResult> ProjectService::apply_blueprint_transaction(
    const std::string& project_id, project::BlueprintTransaction transaction) {
    std::shared_ptr<ProjectHandle> handle;
    std::vector<project::AssetId> affected;
    affected.reserve(transaction.commands.size());
    for (const auto& command : transaction.commands) affected.push_back(command.asset_id);
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end())
            return Result<project::TransactionResult>::Error(
                app_status(ErrorCode::kFileNotFound, "project is not open: " + project_id,
                           "project_id", "Open the project before applying transactions."));
        handle = found->second;
        for (auto& [unused, session] : sessions.entries) {
            (void)unused;
            if (!session.project_binding.has_value() ||
                session.project_binding->project_id != project_id ||
                std::find(affected.begin(), affected.end(), session.project_binding->asset_id) ==
                    affected.end())
                continue;
            if (running(session.summary.lifecycle) ||
                session.summary.lifecycle == SessionLifecycle::kPaused ||
                session.transaction_in_progress) {
                return Result<project::TransactionResult>::Error(app_status(
                    ErrorCode::kInvalidArgument, "project asset has active session work",
                    "session.lifecycle", "Finish or cancel runs before editing the asset."));
            }
        }
        for (auto& [unused, session] : sessions.entries) {
            (void)unused;
            if (session.project_binding.has_value() &&
                session.project_binding->project_id == project_id &&
                std::find(affected.begin(), affected.end(), session.project_binding->asset_id) !=
                    affected.end())
                session.transaction_in_progress = true;
        }
    }

    Result<project::TransactionResult> result = [&] {
        std::lock_guard<std::mutex> project_lock(handle->mutex);
        auto applied = handle->workspace.apply(std::move(transaction));
        if (applied.ok()) maybe_autosave_locked(*handle, applied.value().affected_assets);
        return applied;
    }();
    std::map<project::AssetId, blueprint::BlueprintDocument> refreshed;
    if (result.ok()) {
        std::lock_guard<std::mutex> project_lock(handle->mutex);
        for (const auto& asset_id : result.value().affected_assets) {
            auto asset = handle->workspace.load_working_asset(asset_id);
            if (asset.ok()) refreshed.emplace(asset_id, std::move(asset).value().document);
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto& [unused, session] : sessions.entries) {
            (void)unused;
            if (!session.project_binding.has_value() ||
                session.project_binding->project_id != project_id ||
                std::find(affected.begin(), affected.end(), session.project_binding->asset_id) ==
                    affected.end())
                continue;
            session.transaction_in_progress = false;
            const auto document = refreshed.find(session.project_binding->asset_id);
            if (document == refreshed.end()) continue;
            session.document = document->second;
            session.summary.graph_id = session.document.graph.id;
            session.summary.graph_revision = session.document.revision;
            session.project_binding->loaded_revision = session.document.revision;
            session.project_binding->loaded_digest = session.document.content_digest;
        }
    }
    return result;
}

Result<project::TransactionResult> ProjectService::undo_project_transaction(
    const std::string& project_id, std::string author) {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end())
            return Result<project::TransactionResult>::Error(
                app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                           "Open the project before Undo."));
        for (const auto& [unused, session] : sessions.entries) {
            (void)unused;
            if (session.project_binding.has_value() &&
                session.project_binding->project_id == project_id &&
                (running(session.summary.lifecycle) ||
                 session.summary.lifecycle == SessionLifecycle::kPaused)) {
                return Result<project::TransactionResult>::Error(
                    app_status(ErrorCode::kInvalidArgument, "project has active session work",
                               "session.lifecycle", "Finish or cancel runs before Undo."));
            }
        }
        handle = found->second;
    }
    project::TransactionResult output;
    std::map<project::AssetId, blueprint::BlueprintDocument> refreshed;
    {
        std::lock_guard<std::mutex> project_lock(handle->mutex);
        auto result = handle->workspace.undo(std::move(author));
        if (result.is_error()) return result;
        output = result.value();
        maybe_autosave_locked(*handle, output.affected_assets);
        for (const auto& asset_id : output.affected_assets) {
            auto asset = handle->workspace.load_working_asset(asset_id);
            if (asset.ok()) refreshed.emplace(asset_id, std::move(asset).value().document);
        }
    }
    std::lock_guard<std::mutex> lock(mutex);
    for (auto& [unused, session] : sessions.entries) {
        (void)unused;
        if (!session.project_binding.has_value() ||
            session.project_binding->project_id != project_id)
            continue;
        const auto value = refreshed.find(session.project_binding->asset_id);
        if (value == refreshed.end()) continue;
        session.document = value->second;
        session.summary.graph_id = session.document.graph.id;
        session.summary.graph_revision = session.document.revision;
        session.project_binding->loaded_revision = session.document.revision;
        session.project_binding->loaded_digest = session.document.content_digest;
    }
    return Result<project::TransactionResult>::Ok(std::move(output));
}

Result<project::TransactionResult> ProjectService::redo_project_transaction(
    const std::string& project_id, std::string author) {
    std::shared_ptr<ProjectHandle> handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = entries.find(project_id);
        if (found == entries.end())
            return Result<project::TransactionResult>::Error(
                app_status(ErrorCode::kFileNotFound, "project is not open", "project_id",
                           "Open the project before Redo."));
        for (const auto& [unused, session] : sessions.entries) {
            (void)unused;
            if (session.project_binding.has_value() &&
                session.project_binding->project_id == project_id &&
                (running(session.summary.lifecycle) ||
                 session.summary.lifecycle == SessionLifecycle::kPaused)) {
                return Result<project::TransactionResult>::Error(
                    app_status(ErrorCode::kInvalidArgument, "project has active session work",
                               "session.lifecycle", "Finish or cancel runs before Redo."));
            }
        }
        handle = found->second;
    }
    project::TransactionResult output;
    std::map<project::AssetId, blueprint::BlueprintDocument> refreshed;
    {
        std::lock_guard<std::mutex> project_lock(handle->mutex);
        auto result = handle->workspace.redo(std::move(author));
        if (result.is_error()) return result;
        output = result.value();
        maybe_autosave_locked(*handle, output.affected_assets);
        for (const auto& asset_id : output.affected_assets) {
            auto asset = handle->workspace.load_working_asset(asset_id);
            if (asset.ok()) refreshed.emplace(asset_id, std::move(asset).value().document);
        }
    }
    std::lock_guard<std::mutex> lock(mutex);
    for (auto& [unused, session] : sessions.entries) {
        (void)unused;
        if (!session.project_binding.has_value() ||
            session.project_binding->project_id != project_id)
            continue;
        const auto value = refreshed.find(session.project_binding->asset_id);
        if (value == refreshed.end()) continue;
        session.document = value->second;
        session.summary.graph_id = session.document.graph.id;
        session.summary.graph_revision = session.document.revision;
        session.project_binding->loaded_revision = session.document.revision;
        session.project_binding->loaded_digest = session.document.content_digest;
    }
    return Result<project::TransactionResult>::Ok(std::move(output));
}


}  // namespace openocean::app::engine
