#include "openocean/process/process_pool.hpp"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <deque>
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

#include "pool_state.hpp"
#include "pool_validation.hpp"
namespace openocean::process {
using namespace detail;
namespace {
[[nodiscard]] std::string safe_token(std::string_view value) {
    std::string token;
    token.reserve(value.size());
    for (const auto ch : value) {
        const bool ok =
            (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
        token.push_back(ok ? ch : '_');
    }
    if (token.empty()) token = "worker";
    if (token.size() > 24U) {
        std::uint64_t hash = 1469598103934665603ULL;
        for (const auto ch : value) {
            hash ^= static_cast<std::uint8_t>(ch);
            hash *= 1099511628211ULL;
        }
        std::ostringstream out;
        out << "key-" << std::hex << std::setw(16) << std::setfill('0') << hash;
        token = out.str();
    }
    return token;
}

std::shared_ptr<PersistentProcessWorker> take_expired_idle_locked(PoolState& state,
                                                                  PoolBucket& bucket) {
    if (state.policy.idle_ttl <= std::chrono::milliseconds::zero()) return {};
    const auto now = std::filesystem::file_time_type::clock::now();
    for (auto it = bucket.idle.begin(); it != bucket.idle.end(); ++it) {
        const auto idle_for =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - (*it)->last_used());
        if (idle_for <= state.policy.idle_ttl) continue;
        auto expired = std::move(*it);
        bucket.idle.erase(it);
        --bucket.total;
        ++state.stats.workers_destroyed;
        return expired;
    }
    return {};
}

}  // namespace
ProcessPoolManager::ProcessPoolManager(ProcessPoolPolicy policy,
                                       std::shared_ptr<ProcessWorkerBudget> budget,
                                       const void* budget_owner)
    : state_(std::make_shared<PoolState>(
          policy,
          budget ? std::move(budget) : std::make_shared<ProcessWorkerBudget>(policy.max_workers))) {
    const auto state = state_from(state_);
    state->budget_owner = budget_owner ? budget_owner : state.get();
    const std::weak_ptr<PoolState> weak_state = state;
    state->budget->attach_owner(state.get(), [weak_state] {
        const auto owner = weak_state.lock();
        if (!owner) return false;
        std::shared_ptr<PersistentProcessWorker> idle;
        {
            std::lock_guard lock(owner->mutex);
            for (auto& [_, bucket] : owner->buckets) {
                if (bucket.idle.empty()) continue;
                idle = std::move(bucket.idle.front());
                bucket.idle.pop_front();
                --bucket.total;
                ++owner->stats.workers_destroyed;
                break;
            }
        }
        if (!idle) return false;
        idle->kill();
        owner->cv.notify_all();
        return true;
    });
}

ProcessPoolManager::~ProcessPoolManager() {
    shutdown();
    const auto state = state_from(state_);
    state->budget->detach_owner(state.get());
}

Result<WorkerLease> ProcessPoolManager::acquire(
    const ProcessPoolKey& key, const ProcessWorkerSpec& spec,
    const concurrency::CancellationToken& cancellation) {
    auto key_status = validate_process_pool_key(key);
    if (!key_status.ok()) return Result<WorkerLease>::Error(std::move(key_status));
    auto spec_status = validate_process_worker_spec(spec);
    if (!spec_status.ok()) return Result<WorkerLease>::Error(std::move(spec_status));
    auto state = state_from(state_);
    auto policy_status = validate_process_pool_policy(state->policy);
    if (!policy_status.ok()) return Result<WorkerLease>::Error(std::move(policy_status));

    const auto deadline = std::chrono::steady_clock::now() + state->policy.lease_timeout;
    const auto key_digest = key.semantic_digest();
    if (!key_digest.ok()) return Result<WorkerLease>::Error(key_digest.status());
    const auto key_text = key_digest.value().to_hex();
    std::uint64_t worker_number = 0;

    {
        std::unique_lock<std::mutex> lock(state->mutex);
        while (true) {
            if (state->shutting_down || cancellation.is_cancelled()) {
                return Result<WorkerLease>::Error(
                    process_error(ErrorCode::kCancelled, "process pool is shutting down", "pool",
                                  "Create a new ProcessPoolManager for new work."));
            }
            auto& bucket = state->buckets[key];
            if (auto expired = take_expired_idle_locked(*state, bucket)) {
                lock.unlock();
                expired->kill();
                state->cv.notify_all();
                lock.lock();
                continue;  // Recheck cancellation, shutdown and registry state after cleanup.
            }
            if (!bucket.idle.empty()) {
                // Copy the identity before changing registry accounting.
                WorkerLease lease(state_, bucket.idle.front(), key, true);
                bucket.idle.pop_front();
                ++state->stats.workers_reused;
                ++state->stats.leases_acquired;
                ++state->stats.active_leases;
                state->stats.peak_active_leases =
                    std::max(state->stats.peak_active_leases, state->stats.active_leases);
                return Result<WorkerLease>::Ok(std::move(lease));
            }
            if (bucket.total < state->policy.max_workers) {
                // The shared budget asks registered owners to reclaim idle workers
                // after this lock is released; there is no pool -> cleanup wait edge.
                ++bucket.total;
                worker_number = state->next_worker_id++;
                break;
            }
            (void)state->cv.wait_for(lock, std::chrono::milliseconds(20));
            if (std::chrono::steady_clock::now() >= deadline) {
                ++state->stats.leases_timed_out;
                return Result<WorkerLease>::Error(process_error(
                    ErrorCode::kTimeout, "process pool lease timed out waiting for an idle worker",
                    "lease_timeout",
                    "Increase max_workers, reduce worker runtime, or increase lease_timeout."));
            }
        }
    }

    struct LaunchReservation {
        PoolState& state;
        const ProcessPoolKey& key;
        bool committed = false;
        ~LaunchReservation() {
            if (committed) return;
            std::lock_guard lock(state.mutex);
            const auto found = state.buckets.find(key);
            if (found != state.buckets.end() && found->second.total > 0U) --found->second.total;
            state.cv.notify_all();
        }
    } reservation{*state, key};

    auto permit = state->budget->reserve(state->budget_owner, deadline, cancellation,
                                         state->shutdown_source.token());
    if (permit.is_error()) {
        std::lock_guard lock(state->mutex);
        state->cv.notify_all();
        return Result<WorkerLease>::Error(permit.status());
    }
    {
        std::lock_guard lock(state->mutex);
        if (state->shutting_down || cancellation.is_cancelled()) {
            state->cv.notify_all();
            return Result<WorkerLease>::Error(process_error(ErrorCode::kCancelled,
                                                            "worker launch cancelled", "pool",
                                                            "Create a new run for new work."));
        }
    }
    const auto worker_id = "worker-" + std::to_string(worker_number);
    const auto worker_dir = spec.pool_root / safe_token(key_text) / worker_id;
    auto worker = std::make_shared<PersistentProcessWorker>(spec, key, worker_id, worker_dir,
                                                            std::move(permit).value(),
                                                            state->shutdown_source.token());
    Status started;
    try {
        started = worker->start(cancellation);
    } catch (const std::exception& error) {
        worker->kill();
        started = process_error(
            ErrorCode::kRuntimeError, "worker startup failed: " + std::string(error.what()),
            "worker.start", "Inspect host resource availability and the worker startup contract.");
    } catch (...) {
        worker->kill();
        started = process_error(
            ErrorCode::kRuntimeError, "worker startup failed with an unknown exception",
            "worker.start", "Inspect host resource availability and the worker startup contract.");
    }
    if (!started.ok()) {
        std::lock_guard<std::mutex> lock(state->mutex);
        ++state->stats.workers_destroyed;
        state->cv.notify_all();
        return Result<WorkerLease>::Error(std::move(started));
    }
    WorkerLease acquired;
    {
        std::unique_lock<std::mutex> lock(state->mutex);
        if (state->shutting_down || cancellation.is_cancelled()) {
            ++state->stats.workers_destroyed;
            lock.unlock();
            worker->kill();
            state->cv.notify_all();
            return Result<WorkerLease>::Error(process_error(ErrorCode::kCancelled,
                                                            "worker launch cancelled", "pool",
                                                            "Create a new run for new work."));
        }
        acquired = WorkerLease(state_, worker, key, false);
        reservation.committed = true;
        ++state->stats.workers_started;
        ++state->stats.leases_acquired;
        ++state->stats.active_leases;
        state->stats.peak_active_leases =
            std::max(state->stats.peak_active_leases, state->stats.active_leases);
    }
    return Result<WorkerLease>::Ok(std::move(acquired));
}

const void* ProcessPoolManager::budget_owner() const noexcept {
    return state_from(state_)->budget_owner;
}

std::shared_ptr<ProcessWorkerBudget> ProcessPoolManager::worker_budget() const {
    return state_from(state_)->budget;
}

ProcessPoolStats ProcessPoolManager::stats() const {
    auto state = state_from(state_);
    std::lock_guard<std::mutex> lock(state->mutex);
    auto stats = state->stats;
    for (const auto& [_, bucket] : state->buckets) {
        stats.idle_workers += bucket.idle.size();
        stats.active_workers +=
            bucket.total >= bucket.idle.size() ? bucket.total - bucket.idle.size() : 0U;
    }
    return stats;
}

void ProcessPoolManager::shutdown() {
    auto state = state_from(state_);
    std::deque<std::shared_ptr<PersistentProcessWorker>> workers;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->shutting_down) return;
        state->shutting_down = true;
        state->shutdown_source.cancel();
        for (auto& [_, bucket] : state->buckets) {
            while (!bucket.idle.empty()) {
                workers.push_back(std::move(bucket.idle.front()));
                bucket.idle.pop_front();
                if (bucket.total > 0U) --bucket.total;
            }
        }
    }
    for (auto& worker : workers) {
        if (worker) worker->shutdown();
    }
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->stats.workers_destroyed += workers.size();
        state->cv.notify_all();
    }
}

}  // namespace openocean::process
