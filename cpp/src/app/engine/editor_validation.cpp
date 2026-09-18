#include <filesystem>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "diagnostics.hpp"
#include "document.hpp"
#include "editor.hpp"
#include "openocean/api/runner.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/blueprint/document.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/compiler/graph_compiler.hpp"
#include "openocean/runtime/run_context.hpp"
#include "preparation.hpp"
#include "project_types.hpp"
#include "projects.hpp"
#include "sessions.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
api::RunnerResult GraphEditor::validate_graph(const std::string& session_id) const {
    blueprint::BlueprintDocument document;
    std::unordered_map<std::string, runtime::RunContext::DataPayload> payloads;
    std::optional<ProjectBinding> binding;
    std::shared_ptr<ProjectHandle> project_handle;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = sessions.entries.find(lookup_session_id(session_id));
        if (it == sessions.entries.end()) {
            return invalid_runner_result("session does not exist: " + session_id, "session_id");
        }
        document = it->second.document;
        payloads = runtime_payloads(document);
        binding = it->second.project_binding;
        if (binding.has_value()) {
            const auto project = projects.entries.find(binding->project_id);
            if (project != projects.entries.end()) project_handle = project->second;
        }
    }

    auto inspection =
        std::make_shared<plugin::PackageInspectionSession>(config.performance.metadata_cache_bytes);
    std::vector<PreparedComposite> composites;
    auto composite_status =
        preparation.resolve_composite_nodes(document.graph, composites, inspection);
    if (!composite_status.ok()) {
        return invalid_runner_result(composite_status.message(), "graph.nodes[].plugin_id");
    }
    if (!composites.empty()) {
        auto refreshed = document.refresh_content_digest();
        if (!refreshed.ok()) {
            return invalid_runner_result(refreshed.message(), "blueprint_document.content_digest");
        }
    }
    auto inspected_graph = preparation.inspect_compile_packages(document.graph, inspection);
    if (!inspected_graph.ok()) {
        api::RunnerResult failed;
        failed.stage = api::RunnerStage::kRequestValidation;
        failed.status = api::RunnerStatus::kInvalidRequest;
        failed.diagnostics.push_back(diagnostics::Diagnostic::from_status(inspected_graph));
        return failed;
    }

    auto socket_diagnostics = preparation.validate_socket_graph(document.graph, payloads);
    if (!socket_diagnostics.empty()) {
        api::RunnerResult result;
        result.stage = api::RunnerStage::kRequestValidation;
        result.status = api::RunnerStatus::kInvalidRequest;
        result.diagnostics = std::move(socket_diagnostics);
        return result;
    }

    api::RunnerRequest request;
    request.blueprint_document = std::move(document);
    std::optional<std::unique_lock<std::mutex>> project_lock;
    if (binding.has_value()) {
        if (!project_handle) {
            return invalid_runner_result("bound project is not open", "project_id");
        }
        project_lock.emplace(project_handle->mutex);
        auto inspected = preparation.inspect_project_packages(project_handle->workspace,
                                                              binding->asset_id, inspection);
        if (!inspected.ok()) {
            return invalid_runner_result(inspected.message(), "asset.dependencies");
        }
    }
    auto catalog = preparation.build_compile_catalog(inspection);
    if (catalog.is_error()) {
        return invalid_runner_result(catalog.status().message(), "compile_catalog");
    }
    const auto& catalog_value = *catalog.value();
    request.compile_options = catalog_value.options;
    request.compile_options.plan_id_prefix = "app-validate";
    if (!binding.has_value() && !composites.empty()) {
        compiler::GraphCompiler graph_compiler(catalog_value.types);
        auto compiled =
            graph_compiler.compile(*request.blueprint_document, request.compile_options);
        if (!compiled.ok() || !compiled.plan.has_value()) {
            api::RunnerResult failed;
            failed.stage = api::RunnerStage::kCompile;
            failed.status = api::RunnerStatus::kCompileFailed;
            failed.diagnostics = std::move(compiled.diagnostics);
            return failed;
        }
        request.precompiled_plan = std::move(*compiled.plan);
    }
    if (binding.has_value()) {
        auto root = project_handle->workspace.load_working_asset(binding->asset_id);
        if (!root.ok()) return invalid_runner_result(root.status().message(), "asset_id");
        compiler::BlueprintProgramCompiler program_compiler(catalog_value.types);
        auto compile_root = std::move(root).value();
        compile_root.document = *request.blueprint_document;
        std::set<std::string> external_call_targets;
        for (const auto& prepared : composites) {
            external_call_targets.insert(prepared.package.root_asset.asset_id.value());
        }
        auto program = preparation.compile_working_project(
            program_compiler, compile_root, project_handle->workspace, request.compile_options,
            external_call_targets);
        if (!program.ok() || !program.plan.has_value()) {
            api::RunnerResult failed;
            failed.stage = api::RunnerStage::kCompile;
            failed.status = api::RunnerStatus::kCompileFailed;
            failed.diagnostics = std::move(program.diagnostics);
            return failed;
        }
        request.precompiled_plan = std::move(*program.plan);
        project_lock.reset();
    }
    if (!composites.empty()) {
        if (!request.precompiled_plan.has_value()) {
            return invalid_runner_result("composite package requires a precompiled execution plan",
                                         "execution_plan");
        }
        auto attached = preparation.attach_composite_programs(
            *request.precompiled_plan, composites, catalog_value.types, request.compile_options);
        if (!attached.ok()) {
            api::RunnerResult failed;
            failed.stage = api::RunnerStage::kRequestValidation;
            failed.status = api::RunnerStatus::kInvalidRequest;
            failed.diagnostics.push_back(diagnostics::Diagnostic::from_status(attached));
            return failed;
        }
    }
    api::Runner runner(catalog_value.types);
    return runner.compile(request);
}

}  // namespace openocean::app::engine
