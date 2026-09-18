#include "editor.hpp"

#include <cstdint>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>

#include "openocean/app/openocean_engine.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/project/asset_id.hpp"
#include "openocean/project/project_workspace.hpp"
#include "projects.hpp"
#include "sessions.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Status GraphEditor::apply_graph_patch(const std::string& session_id, const GraphPatch& patch) {
    auto edit = sessions.begin_edit(session_id);
    if (edit.is_error()) return edit.status();
    return apply_graph_patch(edit.value(), patch);
}
Status GraphEditor::apply_graph_patch(SessionEdit& edit, const GraphPatch& patch) {
    const auto& binding = edit.project_binding;
    const auto& session_id = edit.summary.session_id;
    if (!binding) return sessions.apply_patch(edit, patch);
    auto transaction_id = project::AssetId::generate();
    if (transaction_id.is_error()) return transaction_id.status();
    project::BlueprintTransaction transaction;
    transaction.transaction_id = std::move(transaction_id).value();
    transaction.author = "engine:" + session_id;
    project::AssetCommand command;
    command.kind = project::AssetCommandKind::kApplyGraphPatch;
    command.asset_id = binding->asset_id;
    command.expected_revision = binding->loaded_revision;
    command.patch = patch;
    transaction.commands.push_back(std::move(command));
    auto applied =
        projects.apply_blueprint_transaction(binding->project_id, std::move(transaction));
    if (applied.is_error()) return applied.status();
    return sessions.refresh_edit(edit);
}

Status GraphEditor::set_graph_execution_model(const std::string& session_id,
                                              blueprint::GraphExecutionModel model,
                                              std::optional<std::uint64_t> expected_revision) {
    GraphPatch patch;
    patch.expected_revision = expected_revision;
    GraphPatchOperation operation;
    operation.kind = GraphPatchKind::kSetExecutionModel;
    operation.execution_model = model;
    patch.operations.push_back(std::move(operation));
    return apply_graph_patch(session_id, patch);
}

}  // namespace openocean::app::engine
