#include "openocean/app/openocean_engine.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "../composite_package_service.hpp"
#include "openocean/command/command_runtime.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/nodes/builtin_nodes.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/process/protocol_worker_runtime.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"

#include "diagnostics.hpp"
#include "snapshot.hpp"
#include "document.hpp"
#include "catalog.hpp"
#include "resources.hpp"
#include "templates.hpp"
#include "bindings.hpp"
#include "execution.hpp"
#include "observation.hpp"
namespace openocean::app::engine {
Result<debug::DebugSessionStatus> ObservationService::debug_status(const std::string& id) const {
    auto controller = execution.find_debug(id);
    if (!controller) return Result<debug::DebugSessionStatus>::Error(ErrorCode::kInvalidArgument, "debug session does not exist");
    return Result<debug::DebugSessionStatus>::Ok(controller->status());
}
Result<std::vector<debug::DebugCallFrame>> ObservationService::debug_call_stack(const std::string& id) const {
    auto controller = execution.find_debug(id);
    if (!controller) return Result<std::vector<debug::DebugCallFrame>>::Error(ErrorCode::kInvalidArgument, "debug session does not exist");
    return Result<std::vector<debug::DebugCallFrame>>::Ok(controller->call_stack());
}
Result<std::vector<debug::DebugWatchValue>> ObservationService::debug_watch_values(const std::string& id) const {
    auto controller = execution.find_debug(id);
    if (!controller) return Result<std::vector<debug::DebugWatchValue>>::Error(ErrorCode::kInvalidArgument, "debug session does not exist");
    return Result<std::vector<debug::DebugWatchValue>>::Ok(controller->watch_values());
}
Result<EngineRunStatus> ObservationService::run_status(const std::string& run_id) const {
    auto snapshot = execution.read_observation(run_id);
    if (!snapshot.ok()) return Result<EngineRunStatus>::Error(snapshot.status());
    return Result<EngineRunStatus>::Ok(std::move(snapshot).value().status);
}
Result<simulation::SimulationStatus> ObservationService::simulation_status(const std::string& run_id) const {
    auto status = run_status(run_id);
    if (!status.ok()) return Result<simulation::SimulationStatus>::Error(status.status());
    if (!status.value().simulation) return Result<simulation::SimulationStatus>::Error(app_status(
        ErrorCode::kInvalidArgument, "simulation status is not available for run: " + run_id,
        "run_id", "Query a simulation run after its first status is available."));
    return Result<simulation::SimulationStatus>::Ok(*status.value().simulation);
}
EngineResourceStatus ObservationService::resource_status() const { return execution.read_resources(); }
Result<EngineEvents> ObservationService::events_since(const std::string& run_id, std::uint64_t sequence) const {
    auto snapshot = execution.read_observation(run_id);
    if (!snapshot.ok()) return Result<EngineEvents>::Error(snapshot.status());
    auto events = std::move(snapshot).value().events;
    std::erase_if(events.events, [sequence](const auto& event) { return event.sequence <= sequence; });
    return Result<EngineEvents>::Ok(std::move(events));
}
Result<trace::TraceSummary> ObservationService::trace_summary(const std::string& run_id) const {
    fs::path path;
    std::optional<trace::TraceSummary> recorded;
    auto snapshot = execution.read_observation(run_id);
    if (!snapshot.ok()) return Result<trace::TraceSummary>::Error(snapshot.status());
    const auto& state = snapshot.value().status;
    if (state.lifecycle != SessionLifecycle::kCompleted && state.lifecycle != SessionLifecycle::kFailed &&
        state.lifecycle != SessionLifecycle::kCancelled) {
        return Result<trace::TraceSummary>::Error(app_status(
            ErrorCode::kInvalidArgument, "Trace artifact is not finalized for run: " + run_id, "run_id",
            "Use events_since until a terminal state is published."));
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
    auto summary = trace_summary(run_id);
    if (!summary.ok()) return Result<trace::TraceEventPage>::Error(summary.status());
    auto artifact = trace::read_trace_artifact(summary.value().output_path);
    if (!artifact.ok()) return Result<trace::TraceEventPage>::Error(artifact.status());
    return trace::query_trace_artifact(artifact.value(), query);
}

Status ObservationService::build_report(const fs::path& snapshot_path,
                                     const fs::path& report_path) const {
    return write_report_from_snapshot(snapshot_path, report_path);
}

}  // namespace openocean::app::engine
