#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include "diagnostics.hpp"
#include "execution.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/debug/debug_controller.hpp"
#include "openocean/resource/resource_ledger.hpp"

namespace openocean::app::engine {
Result<EngineRunStatus> RunService::read_status(const std::string& run_id) const {
    std::unique_lock lock(mutex);
    auto found = runs.find(lookup_run_id(run_id));
    if (found == runs.end()) {
        lock.unlock();
        return history.status(run_id);
    }
    return Result<EngineRunStatus>::Ok(found->second->status);
}
Result<EngineEvents> RunService::read_events(const std::string& run_id, std::uint64_t sequence,
                                             std::size_t limit) const {
    if (limit == 0 || limit > 1000)
        return Result<EngineEvents>::Error(ErrorCode::kInvalidArgument,
                                           "event page limit must be between 1 and 1000");
    std::unique_lock lock(mutex);
    auto found = runs.find(lookup_run_id(run_id));
    if (found == runs.end()) {
        lock.unlock();
        return history.events(run_id, sequence, limit);
    }
    const auto& run = *found->second;
    EngineEvents copy;
    copy.next_sequence = sequence;
    for (const auto& event : run.events) {
        if (event.sequence <= sequence) continue;
        if (copy.events.size() == limit) break;
        copy.events.push_back(event);
    }
    if (!copy.events.empty()) copy.next_sequence = copy.events.back().sequence;
    const auto published_last = run.next_sequence == 0 ? 0 : run.next_sequence - 1;
    copy.exhausted = copy.next_sequence >= published_last;
    copy.dropped_count = run.dropped_events;
    return Result<EngineEvents>::Ok(std::move(copy));
}
std::shared_ptr<const debug::DebugController> RunService::find_debug(const std::string& id) const {
    std::lock_guard lock(mutex);
    for (const auto& [unused, run] : runs) {
        (void)unused;
        if (run->debug_controller && run->debug_session_id == id) return run->debug_controller;
    }
    return {};
}
EngineResourceStatus RunService::read_resources() const {
    std::lock_guard lock(mutex);
    sample_resources_locked("engine.status");
    EngineResourceStatus status;
    static_cast<resource::ResourceLedgerSummary&>(status) = resource_ledger.summary();
    status.quiescence_status =
        !has_faults_locked() && status.current.observation.quiescent()
            ? Status::Ok()
            : Status::Error(ErrorCode::kResourceExhausted, "Engine resources are not quiescent");
    return status;
}

}  // namespace openocean::app::engine

namespace openocean::app::engine {
nlohmann::json RunService::read_faults() const {
    std::lock_guard lock(mutex);
    auto result = nlohmann::json::array();
    if (reaper_failed.load(std::memory_order_acquire))
        result.push_back(
            {{"run_id", ""},
             {"scope", "engine"},
             {"resource", "worker_reaper"},
             {"recovery_condition", "Drain the retained worker owners and restart the host"},
             {"attempts", 0},
             {"retry_state", "manual_required"}});
    for (const auto& [id, run] : runs) {
        (void)id;
        for (const auto& fault : run->faults.records)
            if (fault.active)
                result.push_back(
                    {{"run_id", run->status.run_id},
                     {"scope", fault.storage_scope ? "storage" : "run"},
                     {"resource", fault.resource},
                     {"recovery_condition", fault.recovery_condition},
                     {"attempts", run->faults.attempts},
                     {"retry_state", run->faults.attempts >= 5 ? "manual_required" : "pending"}});
    }
    return result;
}
}  // namespace openocean::app::engine
