#pragma once

#include "openocean/compiler/execution_plan.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/simulation/checkpoint.hpp"
#include "openocean/simulation/external_event_log.hpp"
#include "openocean/simulation/stateful_executor.hpp"

#include <filesystem>
#include <condition_variable>
#include <chrono>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>
#include <functional>

namespace openocean::runtime { class LanguageStateStore; }

namespace openocean::simulation {

enum class ExternalEventMode : std::uint8_t {
    kDisabled = 0,
    kRecord,
    kReplay,
    kLiveRecord,
};

class SimulationEventControl {
public:
    explicit SimulationEventControl(std::size_t capacity = 1024);
    [[nodiscard]] Status submit(SimulationEvent event);
    void close() noexcept;
    [[nodiscard]] std::vector<SimulationEvent> wait_and_drain(
        std::chrono::milliseconds timeout);
    [[nodiscard]] bool closed_and_empty() const noexcept;

private:
    const std::size_t capacity_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<SimulationEvent> events_;
    std::uint64_t next_external_sequence_ = (std::uint64_t{1} << 63U);
    bool closed_ = false;
};

struct SimulationStatus;

struct SimulationRunOptions {
    std::vector<SimulationEvent> initial_events;
    ExternalEventMode external_event_mode = ExternalEventMode::kDisabled;
    std::filesystem::path external_event_log_path;
    std::filesystem::path checkpoint_path;
    std::filesystem::path resume_checkpoint_path;
    std::string version_lock_digest;
    std::shared_ptr<SimulationEventControl> external_event_control;
    std::function<void(const SimulationStatus&)> status_sink;
};

struct SimulationStatus {
    SimulationRunState state = SimulationRunState::kCompleted;
    std::uint64_t processed_events = 0;
    std::uint64_t emitted_events = 0;
    std::uint64_t pending_events = 0;
    std::optional<std::int64_t> current_time_ns;
    std::filesystem::path checkpoint_path;
    std::filesystem::path external_event_log_path;
    std::string external_event_log_digest;
};

struct SimulationExecutionResult {
    runtime::ExecutionResult execution;
    SimulationStatus simulation;
    Status status = Status::Ok();
};

class SimulationRuntime {
public:
    void set_node_executor_registry(const runtime::NodeExecutorRegistry* registry) noexcept {
        node_executors_ = registry;
    }
    void set_adapter_executor_registry(
        const runtime::ContractAdapterExecutorRegistry* registry) noexcept {
        adapter_executors_ = registry;
    }
    void set_control_runtime_options(const runtime::ControlRuntimeOptions* options) noexcept {
        control_options_ = options;
    }
    void set_stateful_executor_registry(
        const StatefulExecutorFactoryRegistry* registry) noexcept {
        stateful_executors_ = registry;
    }
    void set_blueprint_language_runtime(
        runtime::BlueprintLanguageRuntime* runtime) noexcept {
        blueprint_language_runtime_ = runtime;
    }
    void set_language_state_store(runtime::LanguageStateStore* store) noexcept {
        language_state_store_ = store;
    }

    [[nodiscard]] SimulationExecutionResult execute(
        const compiler::ExecutionPlan& plan, runtime::RunContext& context,
        const SimulationRunOptions& options = {});

private:
    const runtime::NodeExecutorRegistry* node_executors_ = nullptr;
    const runtime::ContractAdapterExecutorRegistry* adapter_executors_ = nullptr;
    const runtime::ControlRuntimeOptions* control_options_ = nullptr;
    const StatefulExecutorFactoryRegistry* stateful_executors_ = nullptr;
    runtime::BlueprintLanguageRuntime* blueprint_language_runtime_ = nullptr;
    runtime::LanguageStateStore* language_state_store_ = nullptr;
};

}  // namespace openocean::simulation
