#pragma once

#include "openocean/debug/debug_controller.hpp"
#include "openocean/compiler/execution_plan.hpp"
#include "openocean/runtime/run_context.hpp"

namespace openocean::debug {

[[nodiscard]] Status capture_node_watches(
    const compiler::PlanNode& node,
    DebugBoundaryKind boundary,
    runtime::RunContext& context,
    DebugController& controller);

}  // namespace openocean::debug
