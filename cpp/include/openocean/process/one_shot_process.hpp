#pragma once
#include "openocean/process/process_pool.hpp"
namespace openocean::process {
// One-shot byte transport. Domain adapters own serialization and interpretation;
// Process owns launch, tree containment, pipes, budget and bounded cleanup.
struct OneShotProcessSpec {
    std::filesystem::path executable;
    std::vector<std::string> arguments;
    std::unordered_map<std::string, std::string> environment;
    std::filesystem::path working_directory;
    std::chrono::steady_clock::time_point deadline;
    std::size_t max_stdout_bytes = 1024U * 1024U;
    std::size_t max_stderr_bytes = 1024U * 1024U;
};
struct OneShotProcessResult {
    Status status = Status::Ok();
    int exit_code = -1;
    bool timed_out = false;
    bool stdout_truncated = false;
    bool stderr_truncated = false;
    std::string stdout_text;
    std::string stderr_text;
};
[[nodiscard]] OneShotProcessResult run_one_shot_process(
    const OneShotProcessSpec& spec, std::string_view stdin_payload,
    const concurrency::CancellationToken& cancellation = {},
    std::shared_ptr<ProcessWorkerBudget> worker_budget = {}, const void* budget_owner = nullptr);
}  // namespace openocean::process
