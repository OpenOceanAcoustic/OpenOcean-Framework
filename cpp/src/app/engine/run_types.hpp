#pragma once
#include <deque>
#include "openocean/cache/cache_store.hpp"
#include <mutex>
#include <thread>

#include "openocean/app/openocean_engine.hpp"
#include "project_types.hpp"
#include "resources.hpp"
#include "session_types.hpp"
#include "run_faults.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
struct RunResourceBundle {
    explicit RunResourceBundle(
        const EngineConfig& config, concurrency::ThreadPool& engine_threads,
        std::shared_ptr<artifact::SharedArtifactBudgetLedger> artifact_budget,
        std::shared_ptr<process::ProcessWorkerBudget> worker_budget)
        : thread_pool(engine_threads),
          process_pool(process_pool_policy(config.process_max_workers), std::move(worker_budget)),
          shared_artifacts(shared_artifact_budget(config), 1, std::move(artifact_budget)) {}

    std::shared_ptr<cache::FileCacheStore> cache;
    std::shared_ptr<memory::BufferBudget> inline_budget;
    concurrency::ThreadPool& thread_pool;
    process::ProcessPoolManager process_pool;
    artifact::SharedArtifactStore shared_artifacts;
    resource::ResourceManager temp_resources;
};
struct PreparedComposite {
    std::string node_id;
    plugin::ResolvedCompositePackage package;
};
class RunEventJournal;
struct RunRecord {
    RunFaults faults;
    bool worker_joined = false;
    bool recovery_in_progress = false;
    std::shared_ptr<RunEventJournal> event_journal;
    bool history_published = false;
    std::mutex event_order;
    bool event_journal_failed = false;
    EngineRunStatus status;
    std::string debug_session_id;
    bool admission_owned = false;
    bool resources_drained = false;
    bool checkpoint_transition = false;
    std::vector<diagnostics::Diagnostic> emergency_diagnostics;
    std::optional<ProjectBinding> prepared_binding;
    std::shared_ptr<ProjectHandle> prepared_project;
    std::shared_ptr<runtime::RunControl> control;
    std::deque<EngineEvent> events;
    std::uint64_t next_sequence = 1;
    std::uint64_t dropped_events = 0;
    std::thread worker;
    std::shared_ptr<RunResourceBundle> resources;
    std::shared_ptr<simulation::SimulationEventControl> simulation_control;
    std::shared_ptr<debug::DebugController> debug_controller;
};
}  // namespace openocean::app::engine
