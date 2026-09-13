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
#include "preparation.hpp"
#include "sessions.hpp"
#include "projects.hpp"
#include "editor.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Status GraphEditor::apply_graph_patch(const std::string& session_id, const GraphPatch& patch) {
    std::optional<ProjectBinding> binding;
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = sessions.entries.find(session_id);
        if (it == sessions.entries.end()) {
            return app_status(ErrorCode::kInvalidArgument, "session does not exist: " + session_id,
                              "session_id", "Create a session before patching its graph.");
        }
        binding = it->second.project_binding;
        if (!binding.has_value()) return sessions.apply_patch_locked(it->second, patch);
    }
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
    auto applied = projects.apply_blueprint_transaction(binding->project_id, std::move(transaction));
    return applied.ok() ? Status::Ok() : applied.status();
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
