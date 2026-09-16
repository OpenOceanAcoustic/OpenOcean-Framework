#pragma once

#include <map>
#include <mutex>

#include "openocean/compiler/execution_plan.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/hybrid_checkpoint.hpp"
#include "openocean/runtime/run_context.hpp"

namespace openocean::runtime {

struct PreparedLanguageProgram;

class LanguageStateStore {
public:
    static constexpr std::size_t kDefaultRunBudget = 64U * 1024U * 1024U;
    [[nodiscard]] bool contains(const StateAddress& address) const;
    [[nodiscard]] std::optional<RunContext::DataPayload> read(const StateAddress& address) const;
    [[nodiscard]] Status commit(const std::map<StateAddress, RunContext::DataPayload>& writes,
                                std::size_t run_budget = kDefaultRunBudget);
    [[nodiscard]] std::string digest() const;
    [[nodiscard]] std::map<StateAddress, RunContext::DataPayload> snapshot() const;
    [[nodiscard]] Status restore(std::map<StateAddress, RunContext::DataPayload> values,
                                 std::size_t run_budget = kDefaultRunBudget);

private:
    friend class BlueprintLanguageRuntime;
    [[nodiscard]] std::shared_ptr<std::mutex> mutex_for_instance(const StateAddress& address);
    mutable std::mutex mutex_;
    std::map<StateAddress, std::weak_ptr<std::mutex>> instance_mutexes_;
    std::map<StateAddress, RunContext::DataPayload> values_;
};

struct LanguageSourceLocation {
    std::string asset_id;
    std::string call_site_path;
    std::string node_id;
    std::string pin_id;
};

struct LanguageInvocationResult {
    std::string frame_id;
    std::map<std::string, RunContext::DataPayload> outputs;
    std::string state_digest;
    bool paused = false;
    bool completed_with_recovery = false;
    std::string checkpoint_json;
};

class BlueprintLanguageRuntime {
public:
    BlueprintLanguageRuntime(const compiler::LanguageProgram& program,
                             const NodeExecutorRegistry& executors,
                             const ContractAdapterExecutorRegistry* adapters,
                             LanguageStateStore& state_store);

    // Calls on one interpreter are serialized. error_location is captured while its lock is held.
    [[nodiscard]] Result<LanguageInvocationResult> invoke(
        std::string_view callable_asset_id, std::string call_site_path,
        std::map<std::string, RunContext::DataPayload> inputs, RunContext& context,
        LanguageSourceLocation* error_location = nullptr);

    [[nodiscard]] Result<LanguageInvocationResult> resume(
        std::string_view checkpoint_json, RunContext& context,
        LanguageSourceLocation* error_location = nullptr);

    [[nodiscard]] LanguageSourceLocation failure_location() const;
    // Use one child interpreter per concurrently activated DAG call instance.
    // Program, executors and state store must outlive every child interpreter.
    [[nodiscard]] std::unique_ptr<BlueprintLanguageRuntime> make_invocation_runtime() const;

private:
    BlueprintLanguageRuntime(const compiler::LanguageProgram& program,
                             const NodeExecutorRegistry& executors,
                             const ContractAdapterExecutorRegistry* adapters,
                             LanguageStateStore& state_store,
                             std::shared_ptr<const PreparedLanguageProgram> prepared);
    [[nodiscard]] Result<LanguageInvocationResult> invoke_frame(
        std::string_view callable_asset_id, std::string call_site_path,
        std::map<std::string, RunContext::DataPayload> inputs, RunContext& context,
        std::map<StateAddress, RunContext::DataPayload>& pending_state, std::size_t depth);

    const compiler::LanguageProgram& program_;
    const NodeExecutorRegistry& executors_;
    const ContractAdapterExecutorRegistry* adapters_;
    LanguageStateStore& state_store_;
    std::shared_ptr<const PreparedLanguageProgram> prepared_;
    std::map<StateAddress, std::uint64_t> invocation_counters_;
    // One language transaction may cross synchronous hybrid executor boundaries.
    // Recursive locking keeps re-entry in the same transaction while serializing
    // mutation of an instance owned by this interpreter.
    mutable std::recursive_mutex invoke_mutex_;
    std::map<StateAddress, RunContext::DataPayload> pending_state_;
    std::vector<std::string> active_asset_ids_;
    std::vector<std::string> active_instance_paths_;
    std::vector<ContextAddress> active_instance_keys_;
    std::vector<std::string> active_frame_ids_;
    std::vector<std::string> transaction_nodes_;
    std::map<std::string, LanguageFrameSource> transaction_frame_sources_;
    std::size_t invoke_depth_ = 0;
    LanguageSourceLocation source_location_;
    LanguageSourceLocation current_location_;
    bool failure_recorded_ = false;
    std::string diagnostic_call_path_;
    std::string diagnostic_node_;
    std::optional<LanguageExecutionCheckpoint> resume_checkpoint_;
};

}  // namespace openocean::runtime
