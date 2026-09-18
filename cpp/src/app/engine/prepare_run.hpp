#pragma once
#include <memory>
#include <variant>

#include "prepared_run.hpp"
#include "run_pipeline.hpp"
namespace openocean::app::engine {
struct RunPreparationInput {
    blueprint::BlueprintDocument document;
    std::optional<ProjectBinding> project_binding;
    std::shared_ptr<ProjectHandle> project;
    std::shared_ptr<RunResourceBundle> resources;
    std::shared_ptr<runtime::RunControl> control;
    std::shared_ptr<simulation::SimulationEventControl> simulation_control;
    std::shared_ptr<debug::DebugController> debug_controller;
};
using PreparedRunResult = std::variant<std::unique_ptr<PreparedRun>, api::RunnerResult>;
class PreparedRunFactory {
public:
    // The only phase with authoring/project/catalog access. Failure returns full
    // Runner diagnostics; success freezes all execution inputs before publication.
    [[nodiscard]] static PreparedRunResult prepare(const EngineConfig& config,
                                                   const RunPreparation& preparation,
                                                   RunPreparationInput input,
                                                   const RunOptions& options,
                                                   const RunExecutionSinks& sinks);
};
}  // namespace openocean::app::engine
