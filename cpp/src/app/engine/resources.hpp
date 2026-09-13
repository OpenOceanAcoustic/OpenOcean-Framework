#pragma once
#include <nlohmann/json.hpp>

#include "openocean/app/openocean_engine.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] process::ProcessPoolPolicy process_pool_policy(std::size_t max_workers = 1);
[[nodiscard]] concurrency::ThreadPoolOptions thread_pool_options(const EngineConfig& config);
[[nodiscard]] artifact::SharedArtifactBudget shared_artifact_budget(const EngineConfig& config);
}  // namespace openocean::app::engine
