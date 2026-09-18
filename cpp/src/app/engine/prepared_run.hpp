#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

#include "openocean/api/runner.hpp"
namespace openocean::app::engine {
struct RunResourceBundle;
class PreparedRunFactory;
// Fully owned execution input. It cannot be moved after registries are wired,
// and exposes no editable graph, session, project, or RunRecord.
class PreparedRun {
public:
    PreparedRun(const PreparedRun&) = delete;
    PreparedRun& operator=(const PreparedRun&) = delete;
    PreparedRun(PreparedRun&&) = delete;
    PreparedRun& operator=(PreparedRun&&) = delete;
    ~PreparedRun();
    [[nodiscard]] const compiler::ExecutionPlan& plan() const noexcept;
    [[nodiscard]] api::RunnerResult execute() const;

private:
    PreparedRun(std::shared_ptr<RunResourceBundle> resources, api::Runner runner,
                runtime::NodeExecutorRegistry executors,
                simulation::StatefulExecutorFactoryRegistry stateful_executors,
                api::RunnerRequest request,
                std::vector<diagnostics::Diagnostic> compile_diagnostics,
                std::map<std::string, std::uint64_t> preparation_timings,
                bool compile_cache_hit);
    const std::shared_ptr<RunResourceBundle> resources_;
    const api::Runner runner_;
    const runtime::NodeExecutorRegistry executors_;
    const simulation::StatefulExecutorFactoryRegistry stateful_executors_;
    const api::RunnerRequest request_;
    const std::vector<diagnostics::Diagnostic> compile_diagnostics_;
    const std::map<std::string, std::uint64_t> preparation_timings_;
    const bool compile_cache_hit_;
    friend class PreparedRunFactory;
};
}  // namespace openocean::app::engine
