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

#include "openocean/process/process_pool.hpp"
#include "pool_state.hpp"
#include "pool_validation.hpp"
namespace openocean::process {
using namespace detail;
namespace {
void release_worker(const std::shared_ptr<PoolState>& state, const ProcessPoolKey& key,
                    const std::shared_ptr<PersistentProcessWorker>& worker,
                    bool reusable) noexcept {
    if (state == nullptr || worker == nullptr) return;
    bool return_to_pool = reusable && worker->alive();
    if (return_to_pool && state->policy.max_requests_per_worker > 0U &&
        worker->request_count() >= state->policy.max_requests_per_worker) {
        return_to_pool = false;
    }
    try {
        if (return_to_pool && state->policy.reset_after_run) {
            return_to_pool = worker->reset(state->policy.lease_timeout);
        }
        if (return_to_pool) return_to_pool = worker->health(state->policy.lease_timeout);
    } catch (...) {
        // A lease destructor must destroy an unhealthy worker even if encoding
        // the reset/health exchange could not allocate memory.
        return_to_pool = false;
    }

    bool returned = false;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->stats.active_leases > 0U) --state->stats.active_leases;
        const auto found = state->buckets.find(key);
        if (return_to_pool && !state->shutting_down && found != state->buckets.end()) {
            try {
                found->second.idle.push_back(worker);
                returned = true;
            } catch (...) {
                // Failed queue growth retires the worker after releasing the registry lock.
            }
        }
        if (!returned) {
            if (found != state->buckets.end() && found->second.total > 0U) --found->second.total;
            ++state->stats.workers_destroyed;
        }
    }
    // Joining pipe readers and process-tree cleanup may block. The physical
    // budget permit stays charged until kill finishes, independently of the registry.
    if (!returned) worker->kill();
    state->cv.notify_all();
}

}  // namespace
WorkerLease::WorkerLease(std::shared_ptr<void> state, std::shared_ptr<void> worker,
                         ProcessPoolKey key, bool reused) noexcept
    : state_(std::move(state)), worker_(std::move(worker)), key_(std::move(key)), reused_(reused) {}

WorkerLease::~WorkerLease() { release(); }

WorkerLease::WorkerLease(WorkerLease&& other) noexcept
    : state_(std::move(other.state_)),
      worker_(std::move(other.worker_)),
      key_(std::move(other.key_)),
      reused_(other.reused_),
      return_to_pool_(other.return_to_pool_) {
    other.return_to_pool_ = false;
}

WorkerLease& WorkerLease::operator=(WorkerLease&& other) noexcept {
    if (this != &other) {
        release();
        state_ = std::move(other.state_);
        worker_ = std::move(other.worker_);
        key_ = std::move(other.key_);
        reused_ = other.reused_;
        return_to_pool_ = other.return_to_pool_;
        other.return_to_pool_ = false;
    }
    return *this;
}

std::string WorkerLease::worker_id() const {
    return worker_ == nullptr ? std::string{} : worker_from(worker_)->worker_id();
}

std::uint64_t WorkerLease::process_id() const noexcept {
    return worker_ == nullptr ? 0U : worker_from(worker_)->process_id();
}

std::size_t WorkerLease::request_count() const noexcept {
    return worker_ == nullptr ? 0U : worker_from(worker_)->request_count();
}

ProcessRunResult WorkerLease::run(const ProcessRunRequest& request) {
    if (worker_ == nullptr) {
        ProcessRunResult result;
        result.request_id = request.request_id;
        result.status =
            process_error(ErrorCode::kInvalidArgument, "process worker lease is invalid", "lease",
                          "Acquire a new worker lease before running.");
        return result;
    }
    auto result = worker_from(worker_)->run(request, reused_);
    if (!result.ok()) {
        if (result.worker_destroyed && state_ != nullptr) {
            auto state = state_from(state_);
            std::lock_guard<std::mutex> lock(state->mutex);
            if (result.status.code() == ErrorCode::kTimeout) {
                ++state->stats.run_timeouts;
            } else {
                ++state->stats.protocol_failures;
            }
        }
        invalidate();
    }
    return result;
}

void WorkerLease::invalidate() noexcept { return_to_pool_ = false; }

void WorkerLease::release() noexcept {
    if (state_ == nullptr || worker_ == nullptr) return;
    release_worker(state_from(state_), key_, worker_from(worker_), return_to_pool_);
    state_.reset();
    worker_.reset();
}

}  // namespace openocean::process
