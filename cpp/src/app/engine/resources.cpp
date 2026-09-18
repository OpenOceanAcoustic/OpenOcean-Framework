#include "resources.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <nlohmann/json.hpp>

#include "openocean/app/openocean_engine.hpp"
#include "openocean/artifact/shared_artifact_store.hpp"
#include "openocean/concurrency/thread_pool_options.hpp"
#include "openocean/process/process_pool.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] process::ProcessPoolPolicy process_pool_policy(std::size_t max_workers) {
    process::ProcessPoolPolicy policy;
    policy.max_workers = std::max<std::size_t>(1, max_workers);
    policy.lease_timeout = std::chrono::milliseconds{5000};
    policy.idle_ttl = std::chrono::milliseconds{1000};
    policy.max_requests_per_worker = 1;
    policy.reset_after_run = false;
    return policy;
}

[[nodiscard]] concurrency::ThreadPoolOptions thread_pool_options(const EngineConfig& config) {
    concurrency::ThreadPoolOptions options;
    options.num_workers = config.thread_pool_workers;
    options.num_io_workers = config.thread_pool_io_workers == 0 ? config.performance.io_workers
                                                                : config.thread_pool_io_workers;
    options.thread_name_prefix = "oo-engine";
    options.enable_detailed_stats = true;
    return options;
}

[[nodiscard]] artifact::SharedArtifactBudget shared_artifact_budget(const EngineConfig& config) {
    artifact::SharedArtifactBudget budget;
    budget.max_total_bytes = config.shared_artifact_budget_bytes;
    budget.max_run_bytes = config.shared_artifact_budget_bytes;
    budget.max_node_bytes = config.shared_artifact_budget_bytes;
    return budget;
}
}  // namespace openocean::app::engine
