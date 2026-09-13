#pragma once
#include "resources.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
class RunResources {
public:
    explicit RunResources(EngineConfig value);
    EngineConfig config;
    concurrency::ThreadPool engine_threads;
    std::shared_ptr<artifact::SharedArtifactBudgetLedger> artifact_budget;
    std::shared_ptr<process::ProcessWorkerBudget> worker_budget;
};

}  // namespace openocean::app::engine
