#include "runner_request_validation.hpp"

#include <filesystem>
#include <utility>
namespace openocean::api::detail {
namespace {
[[nodiscard]] bool graph_supplied(const blueprint::Graph& graph) noexcept {
    return !graph.id.empty() || !graph.nodes.empty() || !graph.edges.empty();
}

diagnostics::Diagnostic runner_error(std::string code, std::string message, std::string field_path,
                                     std::string suggestion) {
    auto diagnostic = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    return diagnostic;
}
}  // namespace
[[nodiscard]] std::vector<diagnostics::Diagnostic> validate_run_request(
    const RunnerRequest& request) {
    std::vector<diagnostics::Diagnostic> diagnostics;
    if (request.run_id.empty()) {
        diagnostics.push_back(
            runner_error("OO-RUNNER-REQUEST-001", "RunnerRequest requires run_id", "run_id",
                         "Provide a stable run id for Runtime events and RunSnapshot."));
    }
    if (request.workflow_name.empty()) {
        diagnostics.push_back(runner_error(
            "OO-RUNNER-REQUEST-002", "RunnerRequest requires workflow_name", "workflow_name",
            "Provide a workflow name for Runtime events and RunSnapshot."));
    }
    if (request.node_executors == nullptr) {
        diagnostics.push_back(runner_error(
            "OO-RUNNER-REQUEST-003", "RunnerRequest requires node executor registry",
            "node_executors", "Install a NodeExecutorRegistry before running a graph."));
    }
    if (request.blueprint_document.has_value() && graph_supplied(request.graph)) {
        diagnostics.push_back(runner_error(
            "OO-RUNNER-REQUEST-005",
            "RunnerRequest cannot contain both BlueprintDocument and legacy Graph",
            "blueprint_document",
            "Use BlueprintDocument as the canonical request or Graph as the compatibility input."));
    }
    if (!request.cache_root.empty()) {
        std::error_code ec;
        const auto exists = std::filesystem::exists(request.cache_root, ec);
        if (ec) {
            diagnostics.push_back(runner_error("OO-RUNNER-REQUEST-004",
                                               "RunnerRequest cache_root cannot be inspected",
                                               "cache_root", "Choose a readable cache root path."));
        } else if (exists && !std::filesystem::is_directory(request.cache_root, ec)) {
            diagnostics.push_back(runner_error(
                "OO-RUNNER-REQUEST-004", "RunnerRequest cache_root must be a directory",
                "cache_root", "Use a directory for Runtime cache storage."));
        }
    }
    if (request.trace_config.has_value() && request.trace_config->enabled &&
        request.trace_config->output_path.empty()) {
        diagnostics.push_back(
            runner_error("OO-RUNNER-REQUEST-TRACE-001", "Enabled trace requires an output path",
                         "trace_config.output_path",
                         "Choose a concrete .ootrace output path before starting Runtime."));
    }
    return diagnostics;
}
}  // namespace openocean::api::detail
