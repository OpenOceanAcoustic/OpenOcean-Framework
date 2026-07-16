#pragma once

#include "openocean/base/status.hpp"
#include "openocean/compiler/execution_plan.hpp"
#include "openocean/runtime/execution_context.hpp"

namespace openocean::runtime {

class ContractAdapterExecutorRegistry;
class BlueprintLanguageRuntime;
class NodeExecutorRegistry;
class RunContext;

/// Executes one plan node in an isolated compatibility context and publishes
/// only declared outputs after the executor returns successfully.
class NodeActivationEngine {
public:
    NodeActivationEngine(const NodeExecutorRegistry* node_executors,
                         const ContractAdapterExecutorRegistry* adapter_executors,
                         BlueprintLanguageRuntime* language_runtime = nullptr) noexcept
        : node_executors_(node_executors),
          adapter_executors_(adapter_executors),
          language_runtime_(language_runtime) {}

    [[nodiscard]] Status execute(const compiler::ExecutionPlan& plan,
                                 const compiler::PlanNode& node,
                                 RunContext& run_context,
                                 const ContextAddress& context,
                                 ActivationId activation_id) const noexcept;

    [[nodiscard]] Status materialize_inputs(const compiler::ExecutionPlan& plan,
                                            const compiler::PlanNode& node,
                                            RunContext& run_context,
                                            const ContextAddress& context,
                                            ActivationId activation_id) const noexcept;

private:
    const NodeExecutorRegistry* node_executors_ = nullptr;
    const ContractAdapterExecutorRegistry* adapter_executors_ = nullptr;
    BlueprintLanguageRuntime* language_runtime_ = nullptr;
};

}  // namespace openocean::runtime
