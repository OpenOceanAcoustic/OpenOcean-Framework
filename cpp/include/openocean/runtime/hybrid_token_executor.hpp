#pragma once

#include "openocean/compiler/execution_plan.hpp"
#include "openocean/runtime/dag_executor.hpp"

namespace openocean::runtime {

class RunContext;
class BlueprintLanguageRuntime;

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

private:
    const NodeExecutorRegistry* node_executors_ = nullptr;
    const ContractAdapterExecutorRegistry* adapter_executors_ = nullptr;
    BlueprintLanguageRuntime* language_runtime_ = nullptr;
};

}  // namespace openocean::runtime
