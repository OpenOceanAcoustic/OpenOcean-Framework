#pragma once

#include "openocean/compiler/execution_plan.hpp"
#include "openocean/debug/debug_controller.hpp"
#include "openocean/runtime/run_context.hpp"

namespace openocean::debug {

[[nodiscard]] Status capture_node_watches(const compiler::PlanNode& node,
                                          DebugBoundaryKind boundary, runtime::RunContext& context,
                                          DebugController& controller,
                                          std::string_view storage_node_id = {});

[[nodiscard]] Status capture_event_watches(std::string_view interface_asset_id,
                                           std::string_view method_id,
                                           const runtime::RunContext::DataPayload& payload,
                                           DebugController& controller);

}  // namespace openocean::debug
