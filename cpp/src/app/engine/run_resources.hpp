#pragma once
#include <shared_mutex>

#include "resources.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
class RunResources {
public:
    explicit RunResources(EngineConfig value);
    EngineConfig config;
    std::shared_ptr<std::shared_mutex> plugin_store_gate = std::make_shared<std::shared_mutex>();
    concurrency::ThreadPool engine_threads;
    std::shared_ptr<artifact::SharedArtifactBudgetLedger> artifact_budget;
    std::shared_ptr<process::ProcessWorkerBudget> worker_budget;
};

}  // namespace openocean::app::engine
