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
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
Result<debug::DebugSessionStatus> ObservationService::debug_status(const std::string& id) const {
    std::lock_guard<std::mutex> lock(execution.mutex);
    for (const auto& [_, run] : execution.runs)
        if (run->debug_controller && run->debug_controller->status().debug_session_id == id)
            return Result<debug::DebugSessionStatus>::Ok(run->debug_controller->status());
    return Result<debug::DebugSessionStatus>::Error(ErrorCode::kInvalidArgument,
                                                    "debug session does not exist");
}

Result<std::vector<debug::DebugCallFrame>> ObservationService::debug_call_stack(
    const std::string& id) const {
    std::lock_guard<std::mutex> lock(execution.mutex);
    for (const auto& [_, run] : execution.runs)
        if (run->debug_controller && run->debug_controller->status().debug_session_id == id)
            return Result<std::vector<debug::DebugCallFrame>>::Ok(
                run->debug_controller->call_stack());
    return Result<std::vector<debug::DebugCallFrame>>::Error(ErrorCode::kInvalidArgument,
                                                             "debug session does not exist");
}

Result<std::vector<debug::DebugWatchValue>> ObservationService::debug_watch_values(
    const std::string& id) const {
    std::lock_guard<std::mutex> lock(execution.mutex);
    for (const auto& [_, run] : execution.runs)
        if (run->debug_controller && run->debug_controller->status().debug_session_id == id)
            return Result<std::vector<debug::DebugWatchValue>>::Ok(
                run->debug_controller->watch_values());
    return Result<std::vector<debug::DebugWatchValue>>::Error(ErrorCode::kInvalidArgument,
                                                              "debug session does not exist");
}

Result<simulation::SimulationStatus> ObservationService::simulation_status(
    const std::string& run_id) const {
    std::lock_guard<std::mutex> lock(execution.mutex);
    const auto it = execution.runs.find(run_id);
    const auto* status = it == execution.runs.end() ? nullptr : &it->second->status.simulation;
    if (status == nullptr || !status->has_value()) {
        return Result<simulation::SimulationStatus>::Error(app_status(
            ErrorCode::kInvalidArgument, "simulation status is not available for run: " + run_id,
            "run_id", "Query a simulation run after its first status is available."));
    }
    return Result<simulation::SimulationStatus>::Ok(**status);
}

Result<EngineRunStatus> ObservationService::run_status(const std::string& run_id) const {
    std::lock_guard<std::mutex> lock(execution.mutex);
    const auto it = execution.runs.find(run_id);
    if (it == execution.runs.end()) {
        return Result<EngineRunStatus>::Error(
            app_status(ErrorCode::kInvalidArgument, "run does not exist: " + run_id, "run_id",
                       "Query only a run created by the engine."));
    }
    return Result<EngineRunStatus>::Ok(it->second->status);
}

EngineResourceStatus ObservationService::resource_status() const {
    std::unique_lock<std::mutex> lock(execution.mutex);
    execution.sample_resources_locked("engine.status");
    const auto summary = execution.resource_ledger.summary();
    EngineResourceStatus status;
    static_cast<resource::ResourceLedgerSummary&>(status) = summary;
    status.quiescence_status =
        summary.current.observation.quiescent()
            ? Status::Ok()
            : Status::Error(ErrorCode::kResourceExhausted, "Engine resources are not quiescent");
    return status;
}

Result<EngineEvents> ObservationService::events_since(const std::string& run_id,
                                                   std::uint64_t sequence) const {
    std::lock_guard<std::mutex> lock(execution.mutex);
    const auto it = execution.runs.find(run_id);
    if (it == execution.runs.end()) {
        return Result<EngineEvents>::Error(
            app_status(ErrorCode::kInvalidArgument, "run does not exist: " + run_id, "run_id",
                       "Read events only for a run created by the engine."));
    }
    EngineEvents out;
    out.dropped_count = it->second->dropped_events;
    out.next_sequence = it->second->next_sequence;
    for (const auto& event : it->second->events) {
        if (event.sequence > sequence) out.events.push_back(event);
    }
    return Result<EngineEvents>::Ok(std::move(out));
}

Result<trace::TraceSummary> ObservationService::trace_summary(const std::string& run_id) const {
    fs::path path;
    std::optional<trace::TraceSummary> recorded;
    {
        std::lock_guard<std::mutex> lock(execution.mutex);
        const auto it = execution.runs.find(run_id);
        if (it == execution.runs.end()) {
            return Result<trace::TraceSummary>::Error(
                app_status(ErrorCode::kInvalidArgument, "run does not exist: " + run_id, "run_id",
                           "Query Trace only for a run created by the engine."));
        }
        const auto lifecycle = it->second->status.lifecycle;
        if (lifecycle != SessionLifecycle::kCompleted && lifecycle != SessionLifecycle::kFailed &&
            lifecycle != SessionLifecycle::kCancelled) {
            return Result<trace::TraceSummary>::Error(app_status(
                ErrorCode::kInvalidArgument, "Trace artifact is not finalized for run: " + run_id,
                "run_id",
                "Use events_since while the run is active, then query Trace at a terminal state."));
        }
        path = it->second->status.trace_path;
        recorded = it->second->status.trace_summary;
    }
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
