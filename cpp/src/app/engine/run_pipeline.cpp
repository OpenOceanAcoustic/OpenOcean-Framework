#include "run_pipeline.hpp"

#include <chrono>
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
    const auto prepare_started = std::chrono::steady_clock::now();
    auto prepared =
        PreparedRunFactory::prepare(config, preparation, std::move(input), options, sinks);
    const auto preparation_us = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - prepare_started).count());
    if (auto* failure = std::get_if<api::RunnerResult>(&prepared)) {
        failure->stage_timings_us["framework_preparation_total"] = preparation_us;
        return std::move(*failure);
    }
    auto result = std::get<std::unique_ptr<PreparedRun>>(prepared)->execute();
    result.stage_timings_us["framework_preparation_total"] = preparation_us;
    return result;
}
}  // namespace openocean::app::engine
