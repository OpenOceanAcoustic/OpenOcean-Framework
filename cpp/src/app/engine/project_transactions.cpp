#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "diagnostics.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/blueprint/document.hpp"
#include "openocean/blueprint/language.hpp"
#include "openocean/blueprint/node.hpp"
#include "openocean/blueprint/pin.hpp"
#include "openocean/project/asset_id.hpp"
#include "openocean/project/models.hpp"
#include "openocean/project/project_workspace.hpp"
#include "project_types.hpp"
#include "projects.hpp"
#include "sessions.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;

namespace {

blueprint::Pin function_parameter_pin(const blueprint::FunctionParameter& parameter,
                                      blueprint::PinDirection direction) {
    blueprint::Pin pin;
    pin.id = parameter.id;
    pin.display_name = parameter.id;
    pin.direction = direction;
    pin.kind = blueprint::PinKind::kData;
    pin.schema_id = parameter.schema_id;
    pin.type_id = parameter.type_id;
    return pin;
}

blueprint::Pin exec_pin(std::string id, blueprint::PinDirection direction,
                        blueprint::ExecOutcomeClass outcome = blueprint::ExecOutcomeClass::kNone);

Status synchronize_function_boundary(project::BlueprintAsset& asset) {
    if (asset.asset_type != "function_blueprint") return Status::Ok();

    auto& graph = asset.document.graph;
    auto find_all = [&](blueprint::LanguageNodeKind kind) {
        std::vector<blueprint::Node*> nodes;
        for (auto& node : graph.nodes)
            if (node.language.kind == kind) nodes.push_back(&node);
        return nodes;
    };
    auto entries = find_all(blueprint::LanguageNodeKind::kEntry);
    auto returns = find_all(blueprint::LanguageNodeKind::kReturn);
    if (entries.size() > 1 || returns.size() > 1) {
        return app_status(ErrorCode::kSchemaViolation,
                          "function Blueprint must have exactly one language Entry and Return",
                          "document.graph.nodes",
                          "Remove duplicate Language.Entry or Language.Return nodes.");
    }

    const auto unique_node_id = [&](std::string base) {
        if (graph.find_node(base) == nullptr) return base;
        for (std::size_t suffix = 2;; ++suffix) {
            auto candidate = base + "." + std::to_string(suffix);
            if (graph.find_node(candidate) == nullptr) return candidate;
        }
    };

    if (entries.empty()) {
        blueprint::Node entry;
        entry.id = unique_node_id("language.entry");
        entry.manifest_node_id = "Language.Entry";
        entry.display_name = "Entry";
        entry.plugin_id = "openocean.language";
        entry.plugin_version = "1";
        entry.abi_version = "pbe05";
        entry.language.kind = blueprint::LanguageNodeKind::kEntry;
        entry.metadata.position_x = 80;
        entry.metadata.position_y = 120;
        if (!graph.add_node(std::move(entry))) {
            return app_status(ErrorCode::kSchemaViolation, "unable to insert function Entry node",
                              "document.graph.nodes", "Repair the function graph and retry.");
        }
    }
    if (returns.empty()) {
        blueprint::Node result;
        result.id = unique_node_id("language.return");
        result.manifest_node_id = "Language.Return";
        result.display_name = "Return";
        result.plugin_id = "openocean.language";
        result.plugin_version = "1";
        result.abi_version = "pbe05";
        result.language.kind = blueprint::LanguageNodeKind::kReturn;
        result.metadata.position_x = 520;
        result.metadata.position_y = 120;
        if (!graph.add_node(std::move(result))) {
            return app_status(ErrorCode::kSchemaViolation,
                              "unable to insert function Return node", "document.graph.nodes",
                              "Repair the function graph and retry.");
        }
    }

    entries = find_all(blueprint::LanguageNodeKind::kEntry);
    returns = find_all(blueprint::LanguageNodeKind::kReturn);
    auto& entry = *entries.front();
    auto& result = *returns.front();
    entry.manifest_node_id = "Language.Entry";
    if (entry.display_name.empty()) entry.display_name = "Entry";
    entry.plugin_id = "openocean.language";
    entry.plugin_version = "1";
    entry.abi_version = "pbe05";
    result.manifest_node_id = "Language.Return";
    if (result.display_name.empty()) result.display_name = "Return";
    result.plugin_id = "openocean.language";
    result.plugin_version = "1";
    result.abi_version = "pbe05";
    entry.inputs.clear();
    entry.outputs.clear();
    result.inputs.clear();
    result.outputs.clear();
    const bool procedural = asset.language.callable.kind != blueprint::CallableKind::kPureFunction;
    graph.execution_model = procedural ? blueprint::GraphExecutionModel::kHybridToken
                                       : blueprint::GraphExecutionModel::kDataflow;
    entry.control.kind = procedural ? blueprint::ControlNodeKind::kEntry
                                    : blueprint::ControlNodeKind::kNone;
    result.control.kind = procedural ? blueprint::ControlNodeKind::kReturn
                                     : blueprint::ControlNodeKind::kNone;
    entry.activation_mode = procedural ? blueprint::NodeActivationMode::kExecAction
                                       : blueprint::NodeActivationMode::kPureData;
    result.activation_mode = entry.activation_mode;
    if (procedural) {
        entry.outputs.push_back(exec_pin("out", blueprint::PinDirection::kOutput));
        result.inputs.push_back(exec_pin("in", blueprint::PinDirection::kInput));
        const bool entry_has_route = std::any_of(
            graph.edges.begin(), graph.edges.end(), [&](const auto& edge) {
                return edge.kind == blueprint::EdgeKind::kExec && edge.from_node_id == entry.id;
            });
        if (!entry_has_route) {
            blueprint::Edge edge;
            edge.id = "language.default-flow";
            edge.from_node_id = entry.id;
            edge.from_pin_id = "out";
            edge.to_node_id = result.id;
            edge.to_pin_id = "in";
            edge.kind = blueprint::EdgeKind::kExec;
            if (!graph.add_edge(std::move(edge))) {
                return app_status(ErrorCode::kSchemaViolation,
                                  "function default execution edge id conflicts",
                                  "document.graph.edges.language.default-flow",
                                  "Rename the conflicting edge before updating the function.");
            }
        }
    } else {
        std::erase_if(graph.edges, [&](const auto& edge) {
            return edge.kind == blueprint::EdgeKind::kExec &&
                   ((edge.from_node_id == entry.id && edge.from_pin_id == "out") ||
                    (edge.to_node_id == result.id && edge.to_pin_id == "in"));
        });
    }
    for (const auto& parameter : asset.language.callable.parameters) {
        if (parameter.direction == blueprint::FunctionParameterDirection::kInput) {
            entry.outputs.push_back(
                function_parameter_pin(parameter, blueprint::PinDirection::kOutput));
        } else {
            result.inputs.push_back(
                function_parameter_pin(parameter, blueprint::PinDirection::kInput));
        }
    }
    return asset.document.refresh_content_digest();
}

blueprint::Pin exec_pin(std::string id, blueprint::PinDirection direction,
                        blueprint::ExecOutcomeClass outcome) {
    blueprint::Pin pin;
    pin.id = id;
    pin.display_name = id;
    pin.direction = direction;
    pin.kind = blueprint::PinKind::kExec;
    pin.exec.outcome_id = id;
    pin.exec.outcome_class = outcome;
    pin.exec.terminal_allowed = direction == blueprint::PinDirection::kOutput &&
                                outcome != blueprint::ExecOutcomeClass::kFailure;
    return pin;
}

void synchronize_call_node(blueprint::Node& node,
                           const blueprint::FunctionSignature& signature) {
    node.inputs.clear();
    node.outputs.clear();
    const bool pure = signature.kind == blueprint::CallableKind::kPureFunction;
    node.activation_mode = pure ? blueprint::NodeActivationMode::kPureData
                                : blueprint::NodeActivationMode::kExecAction;
    if (!pure) {
        node.inputs.push_back(exec_pin("in", blueprint::PinDirection::kInput));
        node.outputs.push_back(exec_pin("completed", blueprint::PinDirection::kOutput,
                                       blueprint::ExecOutcomeClass::kSuccess));
        node.outputs.push_back(exec_pin("failed", blueprint::PinDirection::kOutput,
                                       blueprint::ExecOutcomeClass::kFailure));
    }
    for (const auto& parameter : signature.parameters) {
        auto pin = function_parameter_pin(
            parameter, parameter.direction == blueprint::FunctionParameterDirection::kInput
                           ? blueprint::PinDirection::kInput
                           : blueprint::PinDirection::kOutput);
        if (pin.direction == blueprint::PinDirection::kInput)
            node.inputs.push_back(std::move(pin));
        else
            node.outputs.push_back(std::move(pin));
    }
}

bool compatible_pin(const blueprint::Pin* previous, const blueprint::Pin* next) {
    return previous != nullptr && next != nullptr && previous->id == next->id &&
           previous->direction == next->direction && previous->kind == next->kind &&
           previous->schema_id == next->schema_id && previous->type_id == next->type_id;
}

}  // namespace

Result<project::TransactionResult> ProjectService::create_blueprint_asset(
    const std::string& project_id, project::BlueprintAsset asset, fs::path relative_path,
    std::string author, std::optional<std::uint64_t> expected_sequence) {
    auto synchronized = synchronize_function_boundary(asset);
    if (!synchronized.ok())
        return Result<project::TransactionResult>::Error(std::move(synchronized));
    auto valid = asset.validate();
    if (!valid.ok()) return Result<project::TransactionResult>::Error(std::move(valid));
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
    auto synchronized = synchronize_function_boundary(asset.value());
    if (!synchronized.ok())
        return Result<project::TransactionResult>::Error(std::move(synchronized));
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

    auto assets = list_blueprint_assets(project_id, false);
    if (!assets.ok()) return Result<project::TransactionResult>::Error(assets.status());
    for (const auto& summary : assets.value()) {
        if (summary.asset_id == asset_id) continue;
        auto caller = get_blueprint_asset(project_id, summary.asset_id);
        if (!caller.ok()) return Result<project::TransactionResult>::Error(caller.status());
        bool changed = false;
        for (auto& node : caller.value().document.graph.nodes) {
            if (node.language.kind != blueprint::LanguageNodeKind::kCall ||
                node.language.target_asset_id != asset_id.value())
                continue;
            const auto previous_node = node;
            synchronize_call_node(node, transaction.commands.front().asset->language.callable);
            for (const auto& edge : caller.value().document.graph.edges) {
                const bool outgoing = edge.from_node_id == node.id;
                const bool incoming = edge.to_node_id == node.id;
                if (!outgoing && !incoming) continue;
                const auto& pin_id = outgoing ? edge.from_pin_id : edge.to_pin_id;
                if (compatible_pin(previous_node.find_pin(pin_id), node.find_pin(pin_id))) continue;
                return Result<project::TransactionResult>::Error(app_status(
                    ErrorCode::kInvalidArgument,
                    "function signature change would disconnect asset " +
                        summary.asset_id.value() + ", node " + node.id + ", pin " + pin_id +
                        ", edge " + edge.id,
                    "language.callable.parameters." + pin_id,
                    "Disconnect or migrate the affected edge before changing the parameter."));
            }
            changed = true;
        }
        if (!changed) continue;
        auto refreshed = caller.value().document.refresh_content_digest();
        if (!refreshed.ok())
            return Result<project::TransactionResult>::Error(std::move(refreshed));
        auto valid_caller = caller.value().validate();
        if (!valid_caller.ok())
            return Result<project::TransactionResult>::Error(std::move(valid_caller));
        project::AssetCommand migrate;
        migrate.kind = project::AssetCommandKind::kReplaceDocument;
        migrate.asset_id = summary.asset_id;
        migrate.expected_revision = summary.revision;
        migrate.asset = std::move(caller).value();
        transaction.commands.push_back(std::move(migrate));
    }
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
