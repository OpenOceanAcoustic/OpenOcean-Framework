#pragma once
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>

#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
#include "openocean/compiler/execution_plan.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/runtime/runtime_addresses.hpp"
#include "openocean/simulation/stateful_executor.hpp"

namespace openocean::process {

using ProtocolWorkerPayload = runtime::RunContext::DataPayload;

inline constexpr std::string_view kProtocolWorkerManifestNodeId = "Process.ProtocolWorker";
inline constexpr std::string_view kProtocolWorkerPluginId = "openocean.process";
inline constexpr std::string_view kProtocolWorkerInputPinId = "input";
inline constexpr std::string_view kProtocolWorkerOutputPinId = "output";

struct ProtocolWorkerRuntimeSpec {
    ProcessPoolKey pool_key;
    ProcessWorkerSpec worker;
    std::string input_pin_id = std::string(kProtocolWorkerInputPinId);
    std::string output_pin_id = std::string(kProtocolWorkerOutputPinId);
    std::map<std::string, std::string> snapshot_attributes;
    bool use_pool = true;
};

struct ProtocolWorkerRuntimeResult {
    Status status = Status::Ok();
    ProcessRunResult process;
    ProtocolWorkerPayload output_payload;
    bool pooled = false;

    [[nodiscard]] bool ok() const noexcept { return status.ok(); }
};

class ProtocolWorkerRuntime {
public:
    [[nodiscard]] ProtocolWorkerRuntimeResult run(
        const ProtocolWorkerRuntimeSpec& spec, const ProtocolWorkerPayload& input_payload,
        std::string request_id, std::string run_id, std::string node_id,
        ProcessPoolManager* pool_manager, concurrency::CancellationToken cancellation = {}) const;
};

class ProtocolWorkerSimulationSession {
public:
    ProtocolWorkerSimulationSession() = default;
    ProtocolWorkerSimulationSession(const ProtocolWorkerSimulationSession&) = delete;
    ProtocolWorkerSimulationSession& operator=(const ProtocolWorkerSimulationSession&) = delete;
    ProtocolWorkerSimulationSession(ProtocolWorkerSimulationSession&&) noexcept = default;
    ProtocolWorkerSimulationSession& operator=(ProtocolWorkerSimulationSession&&) noexcept =
        default;

    [[nodiscard]] static Result<ProtocolWorkerSimulationSession> open(
        const ProtocolWorkerRuntimeSpec& spec, ProcessPoolManager& pool, std::string run_id,
        std::string node_id, std::string init_payload_json = "{}",
        concurrency::CancellationToken cancellation = {});
    [[nodiscard]] static Result<ProtocolWorkerSimulationSession> open_value(
        const ProtocolWorkerRuntimeSpec& spec, ProcessPoolManager& pool, std::string run_id,
        std::string node_id, const nlohmann::json& initial_payload,
        concurrency::CancellationToken cancellation = {});
    [[nodiscard]] ProcessRunResult activate_value(const nlohmann::json& payload);
    [[nodiscard]] ProcessRunResult restore_value(const nlohmann::json& payload);
    [[nodiscard]] ProcessRunResult checkpoint_value();
    void set_cancellation_token(concurrency::CancellationToken cancellation) {
        cancellation_ = std::move(cancellation);
    }
    [[nodiscard]] ProcessRunResult activate(std::string payload_json);
    [[nodiscard]] ProcessRunResult checkpoint();
    [[nodiscard]] ProcessRunResult restore(std::string checkpoint_payload_json);
    [[nodiscard]] ProcessRunResult finalize();
    [[nodiscard]] bool valid() const noexcept { return lease_.valid() && !finalized_; }

private:
    enum class Operation { kInitialize, kActivate, kCheckpoint, kRestore, kFinalize };
    [[nodiscard]] ProcessRunResult command(Operation operation, const nlohmann::json& payload);

    WorkerLease lease_;
    concurrency::CancellationToken cancellation_;
    std::string run_id_;
    std::string node_id_;
    std::uint64_t sequence_ = 0;
    bool finalized_ = false;
};

struct ProtocolWorkerRuntimeOptions {
    std::unordered_map<std::string, ProtocolWorkerRuntimeSpec> specs_by_node_id;
    std::unordered_map<runtime::ExecutorKey, ProtocolWorkerRuntimeSpec> specs_by_executor_key;
    std::unordered_map<std::string, ProtocolWorkerRuntimeSpec> specs_by_manifest_node_id;
    std::unordered_map<std::string, ProtocolWorkerPayload> default_inputs_by_node_id;
    ProtocolWorkerPayload default_input_payload = ProtocolWorkerPayload{'{', '}'};
    std::string default_manifest_node_id = std::string(kProtocolWorkerManifestNodeId);
    ProcessPoolManager* pool_manager = nullptr;
    bool require_cache_identity = true;
};

[[nodiscard]] Status validate_protocol_worker_runtime_spec(const ProtocolWorkerRuntimeSpec& spec);

[[nodiscard]] std::string protocol_worker_effective_cache_identity(const ProcessPoolKey& key);

[[nodiscard]] std::map<std::string, std::string> protocol_worker_snapshot_attributes(
    const ProtocolWorkerRuntimeSpec& spec, const ProcessRunResult& result, bool pooled);

[[nodiscard]] Status install_protocol_worker_node_executor(runtime::NodeExecutorRegistry& registry,
                                                           ProtocolWorkerRuntimeOptions options);

[[nodiscard]] Status install_protocol_worker_stateful_executor(
    simulation::StatefulExecutorFactoryRegistry& registry, const ProtocolWorkerRuntimeSpec& spec,
    ProcessPoolManager& pool_manager, std::string run_id,
    concurrency::CancellationToken cancellation = {});

}  // namespace openocean::process
