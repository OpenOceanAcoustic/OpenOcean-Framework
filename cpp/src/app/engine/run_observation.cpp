#include "execution.hpp"
#include "diagnostics.hpp"
namespace openocean::app::engine {
Result<RunService::Observation> RunService::read_observation(const std::string& run_id) const {
    std::lock_guard lock(mutex);
    auto found = runs.find(run_id);
    if (found == runs.end()) return Result<Observation>::Error(app_status(
        ErrorCode::kInvalidArgument, "run does not exist: " + run_id, "run_id", "Query a run created by this engine."));
    const auto& run = *found->second;
    Observation copy;
    copy.status = run.status;
    copy.events.events.assign(run.events.begin(), run.events.end());
    copy.events.next_sequence = run.next_sequence;
    copy.events.dropped_count = run.dropped_events;
    return Result<Observation>::Ok(std::move(copy));
}
std::shared_ptr<const debug::DebugController> RunService::find_debug(const std::string& id) const {
    std::lock_guard lock(mutex);
    for (const auto& [unused, run] : runs) {
        (void)unused;
        if (run->debug_controller && run->debug_controller->status().debug_session_id == id)
            return run->debug_controller;
    }
    return {};
}
EngineResourceStatus RunService::read_resources() const {
    std::lock_guard lock(mutex);
    sample_resources_locked("engine.status");
    EngineResourceStatus status;
    static_cast<resource::ResourceLedgerSummary&>(status) = resource_ledger.summary();
    status.quiescence_status = status.current.observation.quiescent() ? Status::Ok()
        : Status::Error(ErrorCode::kResourceExhausted, "Engine resources are not quiescent");
    return status;
}

}  // namespace openocean::app::engine
