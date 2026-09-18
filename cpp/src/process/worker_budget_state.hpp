#pragma once
#include <condition_variable>
#include <deque>
#include <mutex>

#include "openocean/process/process_pool.hpp"
namespace openocean::process::detail {
struct WorkerBudgetState {
    explicit WorkerBudgetState(std::size_t limit) { stats.max_workers = limit; }
    struct Waiter {
        std::uint64_t ticket;
        const void* owner;
    };
    std::mutex mutex;
    std::condition_variable cv;
    ProcessWorkerBudgetStats stats;
    std::deque<Waiter> waiters;
    std::uint64_t next_ticket = 0;
    const void* last_owner = nullptr;
    std::map<const void*, std::function<bool()>> reclaimers;
};

struct WorkerBudgetPermit {
    explicit WorkerBudgetPermit(std::shared_ptr<WorkerBudgetState> state_in)
        : state(std::move(state_in)) {}
    ~WorkerBudgetPermit() {
        std::lock_guard lock(state->mutex);
        if (release_allowed)
            --state->stats.active_workers;
        else
            ++state->stats.cleanup_failures;
        state->cv.notify_all();
    }
    std::shared_ptr<WorkerBudgetState> state;
    bool release_allowed = true;
};

}  // namespace openocean::process::detail
