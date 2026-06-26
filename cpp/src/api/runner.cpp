#include "openocean/api/runner.hpp"

#include "openocean/cache/cache_store.hpp"
#include "openocean/diagnostics/severity.hpp"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <system_error>
#include <utility>

namespace openocean {
namespace api {

namespace {

[[nodiscard]] bool is_error(const diagnostics::Diagnostic& diagnostic) noexcept {
    return diagnostic.severity == diagnostics::Severity::kError ||
           diagnostic.severity == diagnostics::Severity::kFatal;
}

[[nodiscard]] diagnostics::Diagnostic runner_error(std::string code,
                                                   std::string message,
                                                   std::string field_path,
                                                   std::string suggestion) {
    auto diagnostic = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    return diagnostic;
}

void append_diagnostics(std::vector<diagnostics::Diagnostic>& target,
                        std::vector<diagnostics::Diagnostic> source) {
    target.insert(target.end(),
                  std::make_move_iterator(source.begin()),
                  std::make_move_iterator(source.end()));
}

[[nodiscard]] std::vector<diagnostics::Diagnostic> validate_run_request(
    const RunnerRequest& request) {
    std::vector<diagnostics::Diagnostic> diagnostics;
    if (request.run_id.empty()) {
        diagnostics.push_back(runner_error("OO-RUNNER-REQUEST-001",
                                           "RunnerRequest requires run_id",
                                           "run_id",
                                           "Provide a stable run id for Runtime events and RunSnapshot."));
    }
    if (request.workflow_name.empty()) {
        diagnostics.push_back(runner_error("OO-RUNNER-REQUEST-002",
                                           "RunnerRequest requires workflow_name",
                                           "workflow_name",
                                           "Provide a workflow name for Runtime events and RunSnapshot."));
    }
    if (request.node_executors == nullptr) {
        diagnostics.push_back(runner_error("OO-RUNNER-REQUEST-003",
                                           "RunnerRequest requires node executor registry",
                                           "node_executors",
                                           "Install a NodeExecutorRegistry before running a graph."));
    }
    if (!request.cache_root.empty()) {
        std::error_code ec;
        const auto exists = std::filesystem::exists(request.cache_root, ec);
        if (ec) {
            diagnostics.push_back(runner_error("OO-RUNNER-REQUEST-004",
                                               "RunnerRequest cache_root cannot be inspected",
                                               "cache_root",
                                               "Choose a readable cache root path."));
        } else if (exists && !std::filesystem::is_directory(request.cache_root, ec)) {
            diagnostics.push_back(runner_error("OO-RUNNER-REQUEST-004",
                                               "RunnerRequest cache_root must be a directory",
                                               "cache_root",
                                               "Use a directory for Runtime cache storage."));
        }
    }
    return diagnostics;
}

}  // namespace

std::string_view to_string(RunnerStage stage) noexcept {
    switch (stage) {
        case RunnerStage::kNone: return "none";
        case RunnerStage::kRequestValidation: return "request_validation";
        case RunnerStage::kCompile: return "compile";
        case RunnerStage::kRuntime: return "runtime";
        case RunnerStage::kSnapshot: return "snapshot";
        case RunnerStage::kComplete: return "complete";
    }
    return "none";
}

std::string_view to_string(RunnerStatus status) noexcept {
    switch (status) {
        case RunnerStatus::kUnknown: return "unknown";
        case RunnerStatus::kSucceeded: return "succeeded";
        case RunnerStatus::kInvalidRequest: return "invalid_request";
        case RunnerStatus::kCompileFailed: return "compile_failed";
        case RunnerStatus::kRuntimeFailed: return "runtime_failed";
        case RunnerStatus::kSnapshotFailed: return "snapshot_failed";
    }
    return "unknown";
}

Runner::Runner(types::TypeRegistry registry)
    : compiler_(std::move(registry)) {}

const types::TypeRegistry& Runner::type_registry() const noexcept {
    return compiler_.type_registry();
}

void Runner::set_type_registry(types::TypeRegistry registry) {
    compiler_.set_type_registry(std::move(registry));
}

RunnerResult Runner::compile(const RunnerRequest& request) const {
    RunnerResult result;
    result.stage = RunnerStage::kCompile;
    result.snapshot_path = request.snapshot_path;

    auto compile_result = compiler_.compile(request.graph, request.compile_options);
    result.plan = std::move(compile_result.plan);
    result.diagnostics = std::move(compile_result.diagnostics);
    result.status = result.plan.has_value() &&
                            std::none_of(result.diagnostics.begin(),
                                         result.diagnostics.end(),
                                         is_error)
                        ? RunnerStatus::kSucceeded
                        : RunnerStatus::kCompileFailed;
    if (result.ok()) result.stage = RunnerStage::kComplete;
    return result;
}

RunnerResult Runner::run(const RunnerRequest& request) const {
    RunnerResult result;
    result.stage = RunnerStage::kRequestValidation;
    result.snapshot_path = request.snapshot_path;

    auto request_diagnostics = validate_run_request(request);
    if (!request_diagnostics.empty()) {
        result.status = RunnerStatus::kInvalidRequest;
        result.diagnostics = std::move(request_diagnostics);
        return result;
    }

    result = compile(request);
    if (!result.ok()) return result;

    result.stage = RunnerStage::kRuntime;
    result.status = RunnerStatus::kRuntimeFailed;

    std::unique_ptr<cache::FileCacheStore> cache_store;
    if (!request.cache_root.empty()) {
        cache_store = std::make_unique<cache::FileCacheStore>(request.cache_root.string());
    }

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(request.node_executors);
    executor.set_contract_adapter_executor_registry(request.adapter_executors);
    executor.set_control_runtime_options(request.control_options);

    runtime::RunContext context(request.run_id, request.workflow_name);
    if (request.event_sink) context.set_event_sink(request.event_sink);
    if (cache_store != nullptr) context.set_cache_store(cache_store.get());
    if (!request.snapshot_path.empty()) context.set_run_snapshot_path(request.snapshot_path);

    result.execution = executor.execute(*result.plan, context);
    append_diagnostics(result.diagnostics, context.diagnostic_sink().collect_all());
    result.snapshot_status = context.last_run_snapshot_status();

    if (!result.execution.all_succeeded) {
        result.stage = RunnerStage::kRuntime;
        result.status = RunnerStatus::kRuntimeFailed;
        return result;
    }
    if (!request.snapshot_path.empty() && result.snapshot_status.is_error()) {
        result.stage = RunnerStage::kSnapshot;
        result.status = RunnerStatus::kSnapshotFailed;
        return result;
    }

    result.stage = RunnerStage::kComplete;
    result.status = RunnerStatus::kSucceeded;
    return result;
}

}  // namespace api
}  // namespace openocean

