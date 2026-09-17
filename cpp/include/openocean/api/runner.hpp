#pragma once
/// @file runner.hpp
/// @brief Product-facing Runner API for compile + execute + cache + snapshot.

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "openocean/blueprint/graph.hpp"
#include "openocean/compiler/execution_plan.hpp"
#include "openocean/compiler/graph_compiler.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/runtime/run_control.hpp"
#include "openocean/simulation/runtime.hpp"
#include "openocean/trace/trace_recorder.hpp"

namespace openocean {
namespace api {

enum class RunnerStage {
    kNone = 0,
    kRequestValidation,
    kCompile,
    kRuntime,
    kTrace,
    kSnapshot,
    kComplete,
};

enum class RunnerStatus {
    kUnknown = 0,
    kSucceeded,
    kInvalidRequest,
    kCompileFailed,
    kRuntimeFailed,
    kTraceFailed,
    kSnapshotFailed,
};

struct RunnerRequest {
    std::optional<blueprint::BlueprintDocument> blueprint_document;
    std::optional<compiler::ExecutionPlan> precompiled_plan;
    blueprint::Graph graph;
    compiler::CompileOptions compile_options;
    std::string run_id;
    std::string workflow_name;
    std::filesystem::path cache_root;
    std::shared_ptr<cache::CacheStore> cache_store;
    std::shared_ptr<memory::BufferBudget> inline_budget;
    std::filesystem::path snapshot_path;
    std::filesystem::path resume_snapshot_path;
    const runtime::NodeExecutorRegistry* node_executors = nullptr;
    const runtime::ContractAdapterExecutorRegistry* adapter_executors = nullptr;
    std::shared_ptr<runtime::RunControl> run_control;
    runtime::RunContext::EventSink event_sink;
    std::optional<trace::TraceSessionConfig> trace_config;
    std::shared_ptr<debug::DebugController> debug_controller;
    concurrency::ThreadPool* thread_pool = nullptr;
    resource::ResourceManager* resource_manager = nullptr;
    std::optional<simulation::SimulationRunOptions> simulation_options;
    const simulation::StatefulExecutorFactoryRegistry* stateful_executors = nullptr;
};

struct RunnerResult {
    RunnerStage stage = RunnerStage::kNone;
    RunnerStatus status = RunnerStatus::kUnknown;
    std::optional<compiler::ExecutionPlan> plan;
    runtime::ExecutionResult execution;
    std::vector<diagnostics::Diagnostic> diagnostics;
    std::filesystem::path snapshot_path;
    Status snapshot_status = Status::Ok();
    std::optional<trace::TraceSummary> trace_summary;
    Status trace_status = Status::Ok();
    std::optional<simulation::SimulationStatus> simulation_status;
    std::map<std::string, std::uint64_t> stage_timings_us;
    bool compile_cache_hit = false;

    [[nodiscard]] bool ok() const noexcept { return status == RunnerStatus::kSucceeded; }
};

class Runner {
public:
    Runner() = default;
    explicit Runner(types::TypeRegistry registry);

    [[nodiscard]] const types::TypeRegistry& type_registry() const noexcept;
    void set_type_registry(types::TypeRegistry registry);

    [[nodiscard]] RunnerResult compile(const RunnerRequest& request) const;
    [[nodiscard]] RunnerResult run(const RunnerRequest& request) const;
    [[nodiscard]] RunnerResult resume(const RunnerRequest& request) const;

private:
    compiler::GraphCompiler compiler_;
};

[[nodiscard]] std::string_view to_string(RunnerStage stage) noexcept;
[[nodiscard]] std::string_view to_string(RunnerStatus status) noexcept;

}  // namespace api
}  // namespace openocean
