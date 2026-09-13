#pragma once
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/cache/cache_store.hpp"

namespace openocean::runtime::detail {
class RuntimeSnapshotSession {
public:
    RuntimeSnapshotSession(RunContext& ctx, const compiler::ExecutionPlan& plan);
    ~RuntimeSnapshotSession();
    RuntimeSnapshotSession(const RuntimeSnapshotSession&) = delete;
    RuntimeSnapshotSession& operator=(const RuntimeSnapshotSession&) = delete;
    void write(const ExecutionResult& result);
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

std::string pause_checkpoint_id(const RunContext& ctx, std::string_view plan_id);

}  // namespace openocean::runtime::detail
