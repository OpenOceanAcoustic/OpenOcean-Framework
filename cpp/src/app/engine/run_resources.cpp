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

#include "run_resources.hpp"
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
      worker_budget(
          std::make_shared<process::ProcessWorkerBudget>(config.process_max_workers)) {
    if (config.cache_root.empty()) config.cache_root = config.workspace_root / "cache";
    if (config.snapshot_root.empty())
        config.snapshot_root = config.workspace_root / "snapshots";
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
