#pragma once
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/cache/cache_store.hpp"

namespace openocean::runtime::detail {
Status materialize_declarative_mapping(const compiler::PlanEdge& edge, RunContext& ctx);
}  // namespace openocean::runtime::detail
