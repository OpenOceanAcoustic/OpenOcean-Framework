#include "observation.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "diagnostics.hpp"
#include "execution.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/debug/debug_controller.hpp"
#include "openocean/trace/trace_recorder.hpp"
#include "snapshot.hpp"

namespace openocean::app::engine {
Result<debug::DebugSessionStatus> ObservationService::debug_status(const std::string& id) const {
    auto controller = execution.find_debug(id);
    if (controller == nullptr) {
        auto archived = execution.read_debug_history(id);
        if (!archived.ok()) return Result<debug::DebugSessionStatus>::Error(archived.status());
        return Result<debug::DebugSessionStatus>::Ok(std::move(archived).value().status);
    }
    return Result<debug::DebugSessionStatus>::Ok(controller->status());
}
Result<std::vector<debug::DebugCallFrame>> ObservationService::debug_call_stack(
    const std::string& id) const {
    auto controller = execution.find_debug(id);
    if (controller == nullptr) {
        auto archived = execution.read_debug_history(id);
        if (!archived.ok())
            return Result<std::vector<debug::DebugCallFrame>>::Error(archived.status());
        return Result<std::vector<debug::DebugCallFrame>>::Ok(std::move(archived).value().frames);
    }
    return Result<std::vector<debug::DebugCallFrame>>::Ok(controller->call_stack());
}
Result<std::vector<debug::DebugWatchValue>> ObservationService::debug_watch_values(
    const std::string& id) const {
    auto controller = execution.find_debug(id);
    if (controller == nullptr) {
        auto archived = execution.read_debug_history(id);
        if (!archived.ok())
            return Result<std::vector<debug::DebugWatchValue>>::Error(archived.status());
        return Result<std::vector<debug::DebugWatchValue>>::Ok(std::move(archived).value().watches);
    }
    return Result<std::vector<debug::DebugWatchValue>>::Ok(controller->watch_values());
}
Result<EngineRunStatus> ObservationService::run_status(const std::string& run_id) const {
    auto snapshot = execution.read_status(run_id);
    if (!snapshot.ok()) return Result<EngineRunStatus>::Error(snapshot.status());
    return Result<EngineRunStatus>::Ok(std::move(snapshot).value());
}
Result<simulation::SimulationStatus> ObservationService::simulation_status(
    const std::string& run_id) const {
    auto status = run_status(run_id);
    if (!status.ok()) return Result<simulation::SimulationStatus>::Error(status.status());
    if (!status.value().simulation)
        return Result<simulation::SimulationStatus>::Error(app_status(
            ErrorCode::kInvalidArgument, "simulation status is not available for run: " + run_id,
            "run_id", "Query a simulation run after its first status is available."));
    return Result<simulation::SimulationStatus>::Ok(*status.value().simulation);
}
EngineResourceStatus ObservationService::resource_status() const {
    return execution.read_resources();
}
Result<EngineEvents> ObservationService::events_since(const std::string& run_id,
                                                      std::uint64_t sequence,
                                                      std::size_t limit) const {
    return execution.read_events(run_id, sequence, limit);
}
Result<trace::TraceSummary> ObservationService::trace_summary(const std::string& run_id) const {
    fs::path path;
    std::optional<trace::TraceSummary> recorded;
    auto snapshot = execution.read_status(run_id);
    if (!snapshot.ok()) return Result<trace::TraceSummary>::Error(snapshot.status());
    const auto& state = snapshot.value();
    if (state.lifecycle != SessionLifecycle::kCompleted &&
        state.lifecycle != SessionLifecycle::kFailed &&
        state.lifecycle != SessionLifecycle::kCancelled) {
        return Result<trace::TraceSummary>::Error(app_status(
            ErrorCode::kInvalidArgument, "Trace artifact is not finalized for run: " + run_id,
            "run_id", "Use events_since until a terminal state is published."));
    }
    path = state.trace_path;
    recorded = state.trace_summary;

    if (path.empty() || !recorded.has_value()) {
        return Result<trace::TraceSummary>::Error(
            app_status(ErrorCode::kFileNotFound, "run did not produce a Trace artifact: " + run_id,
                       "run_id", "Start the run with write_trace enabled."));
    }
    auto artifact = trace::read_trace_artifact(path);
    if (!artifact.ok()) return Result<trace::TraceSummary>::Error(artifact.status());
    if (artifact.value().summary.payload_digest != recorded->payload_digest) {
        return Result<trace::TraceSummary>::Error(app_status(
            ErrorCode::kCacheCorrupt, "Trace artifact digest does not match the run record",
            "run_id", "Treat the Trace as damaged and preserve the RunSnapshot for audit."));
    }
    return Result<trace::TraceSummary>::Ok(std::move(artifact).value().summary);
}

Result<trace::TraceEventPage> ObservationService::trace_events(
    const std::string& run_id, const trace::TraceEventQuery& query) const {
    auto state = execution.read_status(run_id);
    if (!state.ok()) return Result<trace::TraceEventPage>::Error(state.status());
    if (!state.value().trace_summary || state.value().trace_path.empty() ||
        (state.value().lifecycle != SessionLifecycle::kCompleted &&
         state.value().lifecycle != SessionLifecycle::kFailed &&
         state.value().lifecycle != SessionLifecycle::kCancelled))
        return Result<trace::TraceEventPage>::Error(ErrorCode::kInvalidArgument,
                                                    "Trace is not finalized");
    return trace_archive.query(state.value().trace_path,
                               state.value().trace_summary->payload_digest, query);
}

Status ObservationService::build_report(const fs::path& snapshot_path,
                                        const fs::path& report_path) const {
    return write_report_from_snapshot(snapshot_path, report_path);
}

}  // namespace openocean::app::engine
