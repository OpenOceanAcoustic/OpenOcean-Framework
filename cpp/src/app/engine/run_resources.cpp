#include "run_resources.hpp"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

#include "openocean/app/openocean_engine.hpp"
#include "openocean/artifact/shared_artifact_store.hpp"
#include "openocean/process/process_pool.hpp"
#include "resources.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
EngineConfig bounded_config(EngineConfig value) {
    auto valid = value.performance.validate();
    if (!valid.ok()) throw std::invalid_argument(valid.message());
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
    inline_budget = std::make_shared<memory::BufferBudget>(config.performance.inline_engine_bytes);
    cache::CachePolicy policy;
    policy.max_bytes = config.performance.cache_bytes;
    policy.max_entries = config.performance.cache_entries;
    policy.max_entry_bytes = config.performance.cache_entry_bytes;
    cache = std::make_shared<cache::FileCacheStore>(config.cache_root.string(), policy);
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

Result<std::shared_ptr<cache::FileCacheStore>> RunResources::cache_for(
    const fs::path& requested) try {
    if (requested.empty()) return Result<std::shared_ptr<cache::FileCacheStore>>::Ok(cache);
    const auto root = fs::weakly_canonical(fs::absolute(requested));
    if (root == fs::weakly_canonical(fs::absolute(config.cache_root)))
        return Result<std::shared_ptr<cache::FileCacheStore>>::Ok(cache);
    {
        std::lock_guard lock(cache_registry_mutex);
        if (const auto found = cache_roots.find(root); found != cache_roots.end())
            if (auto existing = found->second.lock())
                return Result<std::shared_ptr<cache::FileCacheStore>>::Ok(std::move(existing));
    }
    // Constructor filesystem work stays outside the registry gate. Concurrent
    // contenders publish one coordinator; the unused candidate has no owned data.
    auto candidate = std::make_shared<cache::FileCacheStore>(root.string(), cache->policy());
    std::lock_guard lock(cache_registry_mutex);
    std::erase_if(cache_roots, [](const auto& entry) { return entry.second.expired(); });
    auto& slot = cache_roots[root];
    if (auto existing = slot.lock())
        return Result<std::shared_ptr<cache::FileCacheStore>>::Ok(std::move(existing));
    slot = candidate;
    return Result<std::shared_ptr<cache::FileCacheStore>>::Ok(std::move(candidate));
} catch (const std::exception& error) {
    return Result<std::shared_ptr<cache::FileCacheStore>>::Error(ErrorCode::kIoError, error.what());
}

}  // namespace openocean::app::engine
