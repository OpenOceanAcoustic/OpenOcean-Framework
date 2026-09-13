#pragma once

#include "openocean/compiler/execution_plan.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"

#include <map>
#include <mutex>

namespace openocean::runtime {

class LanguageStateStore {
public:
    static constexpr std::size_t kDefaultRunBudget = 64U * 1024U * 1024U;
    [[nodiscard]] bool contains(std::string_view address) const;
    [[nodiscard]] std::optional<RunContext::DataPayload> read(std::string_view address) const;
    [[nodiscard]] Status commit(
        const std::map<std::string, RunContext::DataPayload>& writes,
        std::size_t run_budget = kDefaultRunBudget);
    [[nodiscard]] std::string digest() const;
    [[nodiscard]] std::map<std::string, RunContext::DataPayload> snapshot() const;
    [[nodiscard]] Status restore(
        std::map<std::string, RunContext::DataPayload> values,
        std::size_t run_budget = kDefaultRunBudget);

private:
    mutable std::mutex mutex_;
    std::map<std::string, RunContext::DataPayload> values_;
};

struct LanguageInvocationResult {
    std::string frame_id;
    std::map<std::string, RunContext::DataPayload> outputs;
    std::string state_digest;
};

class BlueprintLanguageRuntime {
public:
    BlueprintLanguageRuntime(
        const compiler::LanguageProgram& program,
        const NodeExecutorRegistry& executors,
        const ContractAdapterExecutorRegistry* adapters,
        LanguageStateStore& state_store);

    [[nodiscard]] Result<LanguageInvocationResult> invoke(
        std::string_view callable_asset_id,
        std::string call_site_path,
        std::map<std::string, RunContext::DataPayload> inputs,
        RunContext& context);

private:
    [[nodiscard]] Result<LanguageInvocationResult> invoke_frame(
        std::string_view callable_asset_id,
        std::string call_site_path,
        std::map<std::string, RunContext::DataPayload> inputs,
        RunContext& context,
        std::map<std::string, RunContext::DataPayload>& pending_state,
        std::size_t depth);

    const compiler::LanguageProgram& program_;
    const NodeExecutorRegistry& executors_;
    const ContractAdapterExecutorRegistry* adapters_;
    LanguageStateStore& state_store_;
    std::map<std::string, std::uint64_t> invocation_counters_;
    // One language transaction may cross synchronous hybrid executor boundaries.
    // Recursive locking keeps re-entry in the same transaction while serializing
    // mutation of an instance owned by this interpreter.
    std::recursive_mutex invoke_mutex_;
    std::map<std::string, RunContext::DataPayload> pending_state_;
    std::vector<std::string> active_asset_ids_;
    std::vector<std::string> active_instance_paths_;
    std::vector<std::string> active_instance_keys_;
    std::vector<std::string> active_frame_ids_;
    std::vector<std::string> transaction_nodes_;
    std::size_t invoke_depth_ = 0;
    std::string diagnostic_call_path_;
    std::string diagnostic_node_;
};

}  // namespace openocean::runtime
