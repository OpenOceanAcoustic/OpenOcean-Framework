#include "prepared_run.hpp"

#include <chrono>
#include <utility>
namespace openocean::app::engine {
namespace {
api::RunnerRequest bind_registries(
    api::RunnerRequest request, const runtime::NodeExecutorRegistry& executors,
    const simulation::StatefulExecutorFactoryRegistry& stateful_executors) {
    request.node_executors = &executors;
    request.stateful_executors = &stateful_executors;
    return request;
}
}  // namespace
PreparedRun::PreparedRun(std::shared_ptr<RunResourceBundle> resources, api::Runner runner,
                         runtime::NodeExecutorRegistry executors,
                         simulation::StatefulExecutorFactoryRegistry stateful_executors,
                         api::RunnerRequest request,
                         std::vector<diagnostics::Diagnostic> compile_diagnostics,
                         std::map<std::string, std::uint64_t> preparation_timings,
                         bool compile_cache_hit)
    : resources_(std::move(resources)),
      runner_(std::move(runner)),
      executors_(std::move(executors)),
      stateful_executors_(std::move(stateful_executors)),
      request_(bind_registries(std::move(request), executors_, stateful_executors_)),
      compile_diagnostics_(std::move(compile_diagnostics)),
      preparation_timings_(std::move(preparation_timings)),
      compile_cache_hit_(compile_cache_hit) {}
PreparedRun::~PreparedRun() = default;
const compiler::ExecutionPlan& PreparedRun::plan() const noexcept {
    return *request_.precompiled_plan;
}
api::RunnerResult PreparedRun::execute() const {
    // Runner retains request/plan checks, checkpoint handling, execution and
    // persistence. It receives a const precompiled request and never recompiles
    // an editable document here. Registries and resource owners outlive the call.
    const auto started = std::chrono::steady_clock::now();
    auto result = runner_.run(request_);
    result.stage_timings_us["runner_total"] = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - started).count());
    for (const auto& [stage, elapsed] : preparation_timings_)
        result.stage_timings_us[stage] = elapsed;
    result.compile_cache_hit = compile_cache_hit_;
    // A request refusal before Runner's compile step has no plan and historically
    // contains no compiler diagnostics. Resume validation occurs after compile.
    if (result.plan.has_value())
        result.diagnostics.insert(result.diagnostics.begin(), compile_diagnostics_.begin(),
                                  compile_diagnostics_.end());
    return result;
}
}  // namespace openocean::app::engine
