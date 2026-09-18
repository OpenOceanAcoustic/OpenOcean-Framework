#pragma once
#include "catalog.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/trace/trace_archive.hpp"
#include "project_types.hpp"
#include "run_resources.hpp"
#include "run_types.hpp"
#include "session_types.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
class RunPreparation;
class SessionService;
class ProjectService;
class GraphEditor;
class RunService;
class PluginService;
class ObservationService {
public:
    ObservationService(const RunService& execution_input,
                       std::size_t trace_bytes = 64U * 1024U * 1024U)
        : execution(execution_input), trace_archive(trace_bytes) {}
    Result<debug::DebugSessionStatus> debug_status(const std::string& id) const;
    Result<std::vector<debug::DebugCallFrame>> debug_call_stack(const std::string& id) const;
    Result<std::vector<debug::DebugWatchValue>> debug_watch_values(const std::string& id) const;
    Result<simulation::SimulationStatus> simulation_status(const std::string& run_id) const;
    Result<EngineRunStatus> run_status(const std::string& run_id) const;
    EngineResourceStatus resource_status() const;
    Result<EngineEvents> events_since(const std::string& run_id, std::uint64_t sequence,
                                      std::size_t limit = 500) const;
    Result<trace::TraceSummary> trace_summary(const std::string& run_id) const;
    Result<trace::TraceEventPage> trace_events(const std::string& run_id,
                                               const trace::TraceEventQuery& query) const;
    Status build_report(const fs::path& snapshot_path, const fs::path& report_path) const;

private:
    const RunService& execution;
    trace::TraceArchive trace_archive;
};

}  // namespace openocean::app::engine
