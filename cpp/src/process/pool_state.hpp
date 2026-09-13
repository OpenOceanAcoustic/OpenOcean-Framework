#pragma once
#include <condition_variable>
#include <deque>
#include <mutex>

#include "persistent_worker.hpp"
namespace openocean::process::detail {
struct PoolBucket {
    std::deque<std::shared_ptr<PersistentProcessWorker>> idle;
    std::size_t total = 0;
};

struct PoolState {
    explicit PoolState(ProcessPoolPolicy policy_in, std::shared_ptr<ProcessWorkerBudget> budget_in)
        : policy(std::move(policy_in)), budget(std::move(budget_in)) {}

    mutable std::mutex mutex;
    std::condition_variable cv;
    ProcessPoolPolicy policy;
    std::shared_ptr<ProcessWorkerBudget> budget;
    const void* budget_owner = nullptr;
    std::map<ProcessPoolKey, PoolBucket> buckets;
    ProcessPoolStats stats;
    bool shutting_down = false;
    concurrency::CancellationTokenSource shutdown_source;
    std::uint64_t next_worker_id = 1;
};

[[nodiscard]] inline std::shared_ptr<PoolState> state_from(const std::shared_ptr<void>& ptr) {
    return std::static_pointer_cast<PoolState>(ptr);
}

[[nodiscard]] inline std::shared_ptr<PersistentProcessWorker> worker_from(
    const std::shared_ptr<void>& ptr) {
    return std::static_pointer_cast<PersistentProcessWorker>(ptr);
}

}  // namespace openocean::process::detail
