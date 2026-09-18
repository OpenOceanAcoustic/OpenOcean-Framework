#pragma once
#include <map>
#include <mutex>
#include <shared_mutex>

#include "openocean/cache/cache_store.hpp"
#include "openocean/memory/buffer_budget.hpp"
#include "resources.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
class RunResources {
public:
    explicit RunResources(EngineConfig value);
    Result<std::shared_ptr<cache::FileCacheStore>> cache_for(const fs::path& root);
    EngineConfig config;
    std::shared_ptr<cache::FileCacheStore> cache;
    std::shared_ptr<memory::BufferBudget> inline_budget;
    std::shared_ptr<std::shared_mutex> plugin_store_gate = std::make_shared<std::shared_mutex>();
    concurrency::ThreadPool engine_threads;
    std::shared_ptr<artifact::SharedArtifactBudgetLedger> artifact_budget;
    std::shared_ptr<process::ProcessWorkerBudget> worker_budget;

private:
    std::mutex cache_registry_mutex;
    std::map<fs::path, std::weak_ptr<cache::FileCacheStore>> cache_roots;
};

}  // namespace openocean::app::engine
