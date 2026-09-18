#pragma once
#include <atomic>
#include <condition_variable>

#include "catalog.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/contracts/identifiers.hpp"
#include "project_types.hpp"
#include "run_history.hpp"
#include "run_resources.hpp"
#include "run_types.hpp"
#include "session_types.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
inline contracts::RunId lookup_run_id(const std::string& wire) {
    auto parsed = contracts::RunId::parse(wire);
    return parsed.ok() ? parsed.value() : contracts::RunId{};
}
using Json = nlohmann::ordered_json;
class RunPreparation;
class SessionService;
class ProjectService;
class GraphEditor;
class PluginService;
class ObservationService;
class RunService {
public:
    RunService(const EngineConfig& config_input, std::mutex& mutex_input,
               SessionService& sessions_input, ProjectService& projects_input,
               RunPreparation& preparation_input, RunResources& resources_input,
               void (*join_failure_probe_input)() = nullptr)
        : config(config_input),
          mutex(mutex_input),
          sessions(sessions_input),
          projects(projects_input),
          preparation(preparation_input),
          resources(resources_input),
          history(config_input.workspace_root / "run_history"),
          join_failure_probe(join_failure_probe_input),
          reaper([this]() noexcept {
              try {
                  reap_loop();
              } catch (...) {
                  reaper_failed.store(true, std::memory_order_release);
              }
          }) {}
    Result<RunHandle> start_run(const std::string& session_id, RunOptions options);
    Result<RunHandle> start_debug_run(const std::string& session_id,
                                      debug::DebugSessionConfig config, RunOptions options);
    Result<EngineRunStatus> run_blocking(const std::string& session_id, RunOptions options);
    Result<RunHandle> resume_run(const std::string& session_id, RunOptions options);
    Status request_pause(const std::string& run_id, std::string reason);
    Status request_cancel(const std::string& run_id);
    Status set_debug_breakpoints(const std::string& id, std::vector<debug::DebugBreakpoint> values);
    Status set_debug_watches(const std::string& id, std::vector<debug::DebugWatch> values);
    Status debug_continue(const std::string& id);
    Status debug_step_into(const std::string& id);
    Status debug_step_over(const std::string& id);
    Status debug_step_event(const std::string& id);
    Status close_debug_session(const std::string& id);
    Status submit_external_event(const std::string& run_id, simulation::SimulationEvent event);
    Status close_external_event_input(const std::string& run_id);
    [[nodiscard]] resource::ResourceObservation observe_resources_locked() const;
    void sample_resources_locked(std::string label) const;
    void append_event_locked(const std::shared_ptr<RunRecord>& run,
                             const runtime::ExecutionEvent& event);
    [[nodiscard]] EngineRunStatus execute_run(const std::string& session_id,
                                              const std::shared_ptr<RunRecord>& run,
                                              blueprint::BlueprintDocument document,
                                              const RunOptions& options);
    [[nodiscard]] Result<std::shared_ptr<RunRecord>> begin_run_locked(
        const std::string& session_id, RunOptions& options, blueprint::BlueprintDocument& document);
    ~RunService();
    void reap_completed_workers();
    void reap_loop();
    void publish_history(const std::shared_ptr<RunRecord>& run);
    void finished_worker(const std::shared_ptr<RunRecord>& run) noexcept;
    void emergency_fail(const std::shared_ptr<RunRecord>& run) noexcept;
    Status begin_maintenance();
    Status request_shutdown();
    void end_maintenance() noexcept;
    EngineRunStatus execute_run_safely(const std::string& session_id,
                                       const std::shared_ptr<RunRecord>& run,
                                       blueprint::BlueprintDocument document,
                                       const RunOptions& options);
    EngineRunStatus fail_run(const std::shared_ptr<RunRecord>& run, std::string message);

    [[nodiscard]] nlohmann::json read_faults() const;
    Status retry_faults(const std::string& run_id);
    Result<EngineRunStatus> read_status(const std::string& run_id) const;
    Result<EngineEvents> read_events(const std::string& run_id, std::uint64_t sequence,
                                     std::size_t limit = 500) const;
    std::shared_ptr<const debug::DebugController> find_debug(const std::string& id) const;
    EngineResourceStatus read_resources() const;
    Result<RunDebugHistory> read_debug_history(const std::string& id) const {
        return history.debug(id);
    }

private:
    [[nodiscard]] Status check_archived_identity(const RunOptions& options) const;
    const EngineConfig& config;
    std::mutex& mutex;
    SessionService& sessions;
    ProjectService& projects;
    RunPreparation& preparation;
    RunResources& resources;
    std::unordered_map<contracts::RunId, std::shared_ptr<RunRecord>> runs;
    std::unordered_set<contracts::RunId> retired_run_ids;
    std::unordered_set<std::string> used_debug_ids;
    std::vector<std::shared_ptr<artifact::SharedArtifactStore>> resolver_artifact_stores;
    std::size_t active_runs = 0;
    std::size_t admitted_runs = 0;
    bool maintenance_active = false;
    [[nodiscard]] bool has_faults_locked(bool storage_only = false) const noexcept;
    bool shutting_down = false;
    mutable resource::ResourceLedger resource_ledger;
    RunHistory history;
    std::condition_variable completed_condition;
    std::deque<std::shared_ptr<RunRecord>> completed_workers;
    bool stop_reaper = false;
    std::atomic<bool> reaper_failed{false};
    // Internal construction seam: production Engine supplies no probe.
    void (*join_failure_probe)() = nullptr;
    std::thread reaper;
    friend class PluginService;
};

}  // namespace openocean::app::engine
