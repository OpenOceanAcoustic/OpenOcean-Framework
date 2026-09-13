#pragma once
#include <functional>

#include "run_types.hpp"
namespace openocean::app::engine {
class RunPreparation;
struct RunExecutionSinks {
    std::function<void(const runtime::ExecutionEvent&)> event;
    std::function<void(const simulation::SimulationStatus&)> simulation;
};
api::RunnerResult execute_prepared_document(const EngineConfig& config,
                                            const RunPreparation& preparation,
                                            const std::shared_ptr<RunRecord>& run,
                                            blueprint::BlueprintDocument document,
                                            const RunOptions& options,
                                            const RunExecutionSinks& sinks);

}  // namespace openocean::app::engine
