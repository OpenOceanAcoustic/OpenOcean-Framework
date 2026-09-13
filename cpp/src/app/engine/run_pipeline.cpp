#include "run_pipeline.hpp"

#include <utility>

#include "prepare_run.hpp"
namespace openocean::app::engine {
api::RunnerResult execute_prepared_document(const EngineConfig& config,
                                            const RunPreparation& preparation,
                                            const std::shared_ptr<RunRecord>& run,
                                            blueprint::BlueprintDocument document,
                                            const RunOptions& options,
                                            const RunExecutionSinks& sinks) {
    // Admission captured these authoring/project handles before launching work.
    // The execution object never retains the mutable lifecycle RunRecord.
    RunPreparationInput input;
    input.document = std::move(document);
    input.project_binding = run->prepared_binding;
    input.project = run->prepared_project;
    input.resources = run->resources;
    input.control = run->control;
    input.simulation_control = run->simulation_control;
    input.debug_controller = run->debug_controller;
    auto prepared =
        PreparedRunFactory::prepare(config, preparation, std::move(input), options, sinks);
    if (auto* failure = std::get_if<api::RunnerResult>(&prepared)) return std::move(*failure);
    return std::get<std::unique_ptr<PreparedRun>>(prepared)->execute();
}
}  // namespace openocean::app::engine
