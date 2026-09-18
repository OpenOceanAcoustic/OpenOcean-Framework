#pragma once

#include <functional>
#include <string_view>

#include "openocean/compiler/execution_plan.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/hybrid_checkpoint.hpp"

namespace openocean::runtime {

class RunContext;
class BlueprintLanguageRuntime;

struct HybridPlanProjection {
    std::function<std::string(std::string_view)> runtime_node_id;
    std::function<std::string(std::string_view)> source_node_id;
};

struct HybridCallRequest {
    std::string target_asset_id;
    std::string node_id;
    std::map<std::string, std::vector<std::uint8_t>> inputs;
};
struct HybridCallCompletion {
    Status status = Status::Ok();
    std::map<std::string, std::vector<std::uint8_t>> outputs;
    std::string frame_id;
    bool completed_with_recovery = false;
};
struct HybridExecutionStep {
    ExecutionResult execution;
    std::optional<HybridExecutionCheckpoint> checkpoint;
    std::optional<HybridCallRequest> call;
};

/// Deterministic exec-token runtime for ExecutionPlan v4 hybrid graphs.
class HybridTokenExecutor {
public:
    HybridTokenExecutor(const NodeExecutorRegistry* node_executors,
                        const ContractAdapterExecutorRegistry* adapter_executors,
                        BlueprintLanguageRuntime* language_runtime = nullptr) noexcept
        : node_executors_(node_executors),
          adapter_executors_(adapter_executors),
          language_runtime_(language_runtime) {}

    [[nodiscard]] ExecutionResult execute(const compiler::ExecutionPlan& plan,
                                          RunContext& context) const;

    [[nodiscard]] HybridExecutionStep step(const compiler::ExecutionPlan& plan, RunContext& context,
                                           const HybridExecutionCheckpoint* checkpoint = nullptr,
                                           const HybridCallCompletion* completion = nullptr,
                                           bool nested_frame = false,
                                           const HybridPlanProjection* projection = nullptr) const;

private:
    const NodeExecutorRegistry* node_executors_ = nullptr;
    const ContractAdapterExecutorRegistry* adapter_executors_ = nullptr;
    BlueprintLanguageRuntime* language_runtime_ = nullptr;
};

}  // namespace openocean::runtime
