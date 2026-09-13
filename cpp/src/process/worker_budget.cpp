#include <algorithm>
#include <array>
#include <condition_variable>
#include <deque>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <mutex>
#include <nlohmann/json.hpp>
#include <numeric>
#include <set>
#include <sstream>
#include <thread>
#include <utility>

#include "openocean/process/process_pool.hpp"
#include "pool_validation.hpp"
#include "worker_budget_state.hpp"
namespace openocean::process {
using namespace detail;
ProcessWorkerBudget::ProcessWorkerBudget(std::size_t max_workers)
    : state_(std::make_shared<WorkerBudgetState>(max_workers)) {}

void ProcessWorkerPermit::mark_cleanup_failed() noexcept {
    if (state_) std::static_pointer_cast<WorkerBudgetPermit>(state_)->release_allowed = false;
}

Result<ProcessWorkerPermit> ProcessWorkerBudget::acquire(
    const void* owner, std::chrono::steady_clock::time_point deadline,
    const concurrency::CancellationToken& cancellation) {
    auto permit = reserve(owner, deadline, cancellation);
    if (permit.is_error()) return Result<ProcessWorkerPermit>::Error(permit.status());
    return Result<ProcessWorkerPermit>::Ok(ProcessWorkerPermit(std::move(permit).value()));
}

ProcessWorkerBudgetStats ProcessWorkerBudget::stats() const {
    const auto state = std::static_pointer_cast<WorkerBudgetState>(state_);
    std::lock_guard lock(state->mutex);
    return state->stats;
}

void ProcessWorkerBudget::attach_owner(const void* owner, std::function<bool()> reclaim_idle) {
    const auto state = std::static_pointer_cast<WorkerBudgetState>(state_);
    std::lock_guard lock(state->mutex);
    state->reclaimers[owner] = std::move(reclaim_idle);
}

void ProcessWorkerBudget::detach_owner(const void* owner) {
    const auto state = std::static_pointer_cast<WorkerBudgetState>(state_);
    std::lock_guard lock(state->mutex);
    state->reclaimers.erase(owner);
}

Result<std::shared_ptr<void>> ProcessWorkerBudget::reserve(
    const void* owner, std::chrono::steady_clock::time_point deadline,
    const concurrency::CancellationToken& cancellation,
    const concurrency::CancellationToken& owner_shutdown) {
    const auto state = std::static_pointer_cast<WorkerBudgetState>(state_);
    std::unique_lock lock(state->mutex);
    if (state->stats.max_workers == 0)
        return Result<std::shared_ptr<void>>::Error(
            process_error(ErrorCode::kInvalidArgument, "worker budget must be positive",
                          "worker_budget", "Configure a positive engine-wide worker limit."));
    const auto ticket = state->next_ticket++;
    state->waiters.push_back({ticket, owner});
    // Exceptions in callbacks or allocations must not strand a ticket that can
    // become the permanently selected waiter after its caller has unwound.
    struct WaitingTicket {
        WorkerBudgetState& state;
        std::unique_lock<std::mutex>& lock;
        std::uint64_t ticket;
        ~WaitingTicket() {
            if (!lock.owns_lock()) lock.lock();
            std::erase_if(state.waiters,
                          [this](const auto& waiter) { return waiter.ticket == ticket; });
            state.cv.notify_all();
        }
    } waiting{*state, lock, ticket};
    while (true) {
        const bool cancelled = cancellation.is_cancelled() || owner_shutdown.is_cancelled();
        if (cancelled || std::chrono::steady_clock::now() >= deadline) {
            std::erase_if(state->waiters,
                          [ticket](const auto& waiter) { return waiter.ticket == ticket; });
            state->cv.notify_all();
            return Result<std::shared_ptr<void>>::Error(process_error(
                cancelled ? ErrorCode::kCancelled : ErrorCode::kTimeout,
                cancelled ? "worker budget wait cancelled" : "worker budget wait timed out",
                "worker_budget", "Release idle workers or wait for an active run to complete."));
        }
        auto next =
            std::find_if(state->waiters.begin(), state->waiters.end(),
                         [&](const auto& waiter) { return waiter.owner != state->last_owner; });
        if (next == state->waiters.end()) next = state->waiters.begin();
        if (next->ticket == ticket && state->stats.active_workers < state->stats.max_workers) {
            // Allocate before accounting so allocation failure cannot leak a slot.
            auto permit = std::make_shared<WorkerBudgetPermit>(state);
            ++state->stats.active_workers;
            state->stats.peak_workers =
                std::max(state->stats.peak_workers, state->stats.active_workers);
            state->last_owner = owner;
            state->waiters.erase(next);
            state->cv.notify_all();
            return Result<std::shared_ptr<void>>::Ok(std::move(permit));
        }
        // Ask owners to retire unused workers without holding the budget lock.
        // Owners alone mutate their pool and resources; active leases are never reclaimed.
        std::vector<std::function<bool()>> reclaimers;
        if (state->stats.active_workers >= state->stats.max_workers) {
            for (const auto& [_, reclaim] : state->reclaimers) reclaimers.push_back(reclaim);
        }
        lock.unlock();
        bool reclaimed = false;
        try {
            reclaimed = std::any_of(reclaimers.begin(), reclaimers.end(),
                                    [](const auto& reclaim) { return reclaim(); });
        } catch (const std::exception& error) {
            return Result<std::shared_ptr<void>>::Error(process_error(
                ErrorCode::kRuntimeError, "worker reclaimer failed: " + std::string(error.what()),
                "worker_budget.reclaimer",
                "Inspect the owning pool cleanup diagnostic before retrying."));
        } catch (...) {
            return Result<std::shared_ptr<void>>::Error(process_error(
                ErrorCode::kRuntimeError, "worker reclaimer failed with an unknown exception",
                "worker_budget.reclaimer",
                "Inspect the owning pool cleanup diagnostic before retrying."));
        }
        lock.lock();
        if (!reclaimed) (void)state->cv.wait_for(lock, std::chrono::milliseconds(20));
    }
}

}  // namespace openocean::process
