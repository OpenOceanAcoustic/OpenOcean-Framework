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
    std::lock_guard lock(mutex);
    auto found = runs.find(lookup_run_id(run_id));
    if (found == runs.end())
        return Result<EngineRunStatus>::Error(app_status(ErrorCode::kInvalidArgument,
                                                         "run does not exist: " + run_id, "run_id",
                                                         "Query a run created by this engine."));
    return Result<EngineRunStatus>::Ok(found->second->status);
}
Result<EngineEvents> RunService::read_events(const std::string& run_id,
                                             std::uint64_t sequence) const {
    std::lock_guard lock(mutex);
    auto found = runs.find(lookup_run_id(run_id));
    if (found == runs.end())
        return Result<EngineEvents>::Error(app_status(ErrorCode::kInvalidArgument,
                                                      "run does not exist: " + run_id, "run_id",
                                                      "Query a run created by this engine."));
    const auto& run = *found->second;
    EngineEvents copy;
    for (const auto& event : run.events)
        if (event.sequence > sequence) copy.events.push_back(event);
    copy.next_sequence = run.next_sequence;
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
        !cleanup_fault && status.current.observation.quiescent()
            ? Status::Ok()
            : Status::Error(ErrorCode::kResourceExhausted, "Engine resources are not quiescent");
    return status;
}

}  // namespace openocean::app::engine
