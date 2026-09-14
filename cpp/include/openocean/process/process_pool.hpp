#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <unordered_map>
#include <vector>

#include "openocean/artifact/shared_artifact_store.hpp"
#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
#include "openocean/concurrency/cancellation_token.hpp"
#include "openocean/hashing/digest.hpp"

namespace openocean::process {

inline constexpr const char* kProcessWorkerProtocol = "openocean.process_worker.v3";
inline constexpr const char* kProcessWorkerProtocolV2 = "openocean.process_worker.v2";
inline constexpr const char* kProcessWorkerProtocolV3 = "openocean.process_worker.v3";
inline constexpr const char* kProcessWorkerProtocolV4 = "openocean.process_worker.v4";

struct ProcessWorkerSpec {
    std::filesystem::path executable;
    std::vector<std::string> arguments;
    std::filesystem::path pool_root;
    std::unordered_map<std::string, std::string> environment;
    std::string protocol_version = kProcessWorkerProtocol;
    std::string cache_identity;
    std::string executable_digest;
    std::string environment_fingerprint;
    std::chrono::milliseconds init_timeout{30000};
    std::chrono::milliseconds run_timeout{30000};
    std::chrono::milliseconds control_timeout{5000};
    std::size_t max_stdout_bytes = 1024U * 1024U;
    std::size_t max_stderr_bytes = 64U * 1024U;
    std::size_t max_message_bytes = 1024U * 1024U;
    artifact::SharedArtifactStore* shared_artifacts = nullptr;
};

struct ProcessPoolKey {
    std::string plugin_id;
    std::string plugin_version;
    std::string abi_version;
    std::string manifest_node_id;
    std::string cache_identity;
    std::string executable_digest;
    std::string protocol_version = kProcessWorkerProtocol;
    std::string environment_fingerprint;
    std::uint64_t generation = 0;

    [[nodiscard]] nlohmann::json to_json_object() const;
    [[nodiscard]] Result<hashing::Digest> semantic_digest() const;
    [[nodiscard]] std::string to_string() const;
    [[nodiscard]] bool operator==(const ProcessPoolKey& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const ProcessPoolKey& rhs) const noexcept {
        return !(*this == rhs);
    }
    [[nodiscard]] bool operator<(const ProcessPoolKey& rhs) const noexcept;
};

struct ProcessPoolPolicy {
    std::size_t max_workers = 1;
    std::chrono::milliseconds lease_timeout{1000};
    std::chrono::milliseconds idle_ttl{30000};
    std::size_t max_requests_per_worker = 128;
    bool reset_after_run = true;
};

struct ProcessPoolStats {
    std::size_t workers_started = 0;
    std::size_t workers_reused = 0;
    std::size_t workers_destroyed = 0;
    std::size_t leases_acquired = 0;
    std::size_t leases_timed_out = 0;
    std::size_t active_leases = 0;
    std::size_t peak_active_leases = 0;
    std::size_t protocol_failures = 0;
    std::size_t run_timeouts = 0;
    std::size_t idle_workers = 0;
    std::size_t active_workers = 0;
};

struct ProcessRunRequest {
    // In-memory control only; never serialized or included in cache identity.
    concurrency::CancellationToken cancellation;
    std::string request_id;
    std::string run_id;
    std::string node_id;
    std::string command = "run";
    std::string payload_json;  // Explicit legacy DTO; exclusive with payload.
    std::chrono::milliseconds timeout{0};
    std::optional<nlohmann::json> payload;
};

struct ProcessRunResult {
    Status status = Status::Ok();
    std::string request_id;
    std::string payload_json;  // Legacy request callers receive an encoded response.
    std::string stderr_text;
    std::string worker_id;
    std::uint64_t process_id = 0;
    std::size_t request_index = 0;
    bool reused_worker = false;
    bool worker_destroyed = false;
    std::optional<nlohmann::json> payload;

    [[nodiscard]] bool ok() const noexcept { return status.ok(); }
};

class ProcessPoolManager;

class WorkerLease {
public:
    WorkerLease() = default;
    ~WorkerLease();

    WorkerLease(const WorkerLease&) = delete;
    WorkerLease& operator=(const WorkerLease&) = delete;
    WorkerLease(WorkerLease&& other) noexcept;
    WorkerLease& operator=(WorkerLease&& other) noexcept;

    [[nodiscard]] bool valid() const noexcept { return worker_ != nullptr; }
    [[nodiscard]] bool reused() const noexcept { return reused_; }
    [[nodiscard]] std::string worker_id() const;
    [[nodiscard]] std::uint64_t process_id() const noexcept;
    [[nodiscard]] std::size_t request_count() const noexcept;

    [[nodiscard]] ProcessRunResult run(const ProcessRunRequest& request);
    void invalidate() noexcept;

private:
    friend class ProcessPoolManager;

    WorkerLease(std::shared_ptr<void> state, std::shared_ptr<void> worker, ProcessPoolKey key,
                bool reused) noexcept;

    void release() noexcept;

    std::shared_ptr<void> state_;
    std::shared_ptr<void> worker_;
    ProcessPoolKey key_;
    bool reused_ = false;
    bool return_to_pool_ = true;
};

class ProcessWorkerPermit {
public:
    ProcessWorkerPermit() = default;
    ProcessWorkerPermit(const ProcessWorkerPermit&) = delete;
    ProcessWorkerPermit& operator=(const ProcessWorkerPermit&) = delete;
    ProcessWorkerPermit(ProcessWorkerPermit&&) noexcept = default;
    ProcessWorkerPermit& operator=(ProcessWorkerPermit&&) noexcept = default;
    // Keep the capacity charged when the OS did not confirm cleanup.
    void mark_cleanup_failed() noexcept;

private:
    friend class ProcessWorkerBudget;
    explicit ProcessWorkerPermit(std::shared_ptr<void> state) : state_(std::move(state)) {}
    std::shared_ptr<void> state_;
};

struct ProcessWorkerBudgetStats {
    std::size_t max_workers = 0;
    std::size_t active_workers = 0;  // includes reservations, leased and idle workers
    std::size_t peak_workers = 0;
    std::size_t cleanup_failures = 0;
};

// Share one instance across per-run managers to impose an engine-wide cap.
class ProcessWorkerBudget {
public:
    explicit ProcessWorkerBudget(std::size_t max_workers = 8);
    [[nodiscard]] ProcessWorkerBudgetStats stats() const;
    [[nodiscard]] Result<ProcessWorkerPermit> acquire(
        const void* owner, std::chrono::steady_clock::time_point deadline,
        const concurrency::CancellationToken& cancellation = {});

private:
    friend class ProcessPoolManager;
    void attach_owner(const void* owner, std::function<bool()> reclaim_idle);
    void detach_owner(const void* owner);
    [[nodiscard]] Result<std::shared_ptr<void>> reserve(
        const void* owner, std::chrono::steady_clock::time_point deadline,
        const concurrency::CancellationToken& cancellation,
        const concurrency::CancellationToken& owner_shutdown = {});
    std::shared_ptr<void> state_;
};

class ProcessPoolManager {
public:
    explicit ProcessPoolManager(ProcessPoolPolicy policy = {},
                                std::shared_ptr<ProcessWorkerBudget> budget = nullptr,
                                const void* budget_owner = nullptr);
    ~ProcessPoolManager();

    ProcessPoolManager(const ProcessPoolManager&) = delete;
    ProcessPoolManager& operator=(const ProcessPoolManager&) = delete;
    ProcessPoolManager(ProcessPoolManager&&) = delete;
    ProcessPoolManager& operator=(ProcessPoolManager&&) = delete;

    [[nodiscard]] Result<WorkerLease> acquire(
        const ProcessPoolKey& key, const ProcessWorkerSpec& spec,
        const concurrency::CancellationToken& cancellation = {});
    [[nodiscard]] ProcessPoolStats stats() const;
    [[nodiscard]] const void* budget_owner() const noexcept;
    [[nodiscard]] std::shared_ptr<ProcessWorkerBudget> worker_budget() const;
    void shutdown();

private:
    std::shared_ptr<void> state_;
};

[[nodiscard]] Status validate_process_worker_spec(const ProcessWorkerSpec& spec);
[[nodiscard]] Status validate_process_pool_key(const ProcessPoolKey& key);
[[nodiscard]] Status validate_process_pool_policy(const ProcessPoolPolicy& policy);
[[nodiscard]] std::map<std::string, std::string> process_pool_snapshot_attributes(
    const ProcessPoolKey& key, const ProcessRunResult& result);

}  // namespace openocean::process
