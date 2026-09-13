#include "run_resources.hpp"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <utility>

#include "openocean/app/openocean_engine.hpp"
#include "openocean/artifact/shared_artifact_store.hpp"
#include "openocean/process/process_pool.hpp"
#include "resources.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
EngineConfig bounded_config(EngineConfig value) {
    value.max_concurrent_runs = value.max_concurrent_runs == 0
                                    ? kMaxActiveRuns
                                    : std::min(value.max_concurrent_runs, kMaxActiveRuns);
    value.process_max_workers = value.process_max_workers == 0
                                    ? kMaxManagedWorkers
                                    : std::min(value.process_max_workers, kMaxManagedWorkers);
    value.shared_artifact_budget_bytes =
        value.shared_artifact_budget_bytes == 0
            ? kMaxSharedArtifactBytes
            : std::min(value.shared_artifact_budget_bytes, kMaxSharedArtifactBytes);
    return value;
}
RunResources::RunResources(EngineConfig value)
    : config(bounded_config(std::move(value))),
      engine_threads(thread_pool_options(config)),
      artifact_budget(std::make_shared<artifact::SharedArtifactBudgetLedger>(
          config.shared_artifact_budget_bytes)),
      worker_budget(std::make_shared<process::ProcessWorkerBudget>(config.process_max_workers)) {
    if (config.cache_root.empty()) config.cache_root = config.workspace_root / "cache";
    if (config.snapshot_root.empty()) config.snapshot_root = config.workspace_root / "snapshots";
    if (config.report_root.empty()) config.report_root = config.workspace_root / "reports";
    if (config.trace_root.empty()) config.trace_root = config.workspace_root / "traces";
    if (config.process_pool_root.empty()) {
        config.process_pool_root = config.workspace_root / "process_pool";
    }
    if (config.export_root.empty()) config.export_root = config.workspace_root / "exports";
    if (config.max_concurrent_runs == 0U) config.max_concurrent_runs = 4;
    if (config.event_ring_capacity == 0U) config.event_ring_capacity = 1;
}

}  // namespace openocean::app::engine
