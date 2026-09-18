#pragma once
/// @file execution_plan_validator.hpp
/// @brief Core execution-plan gate used before entering Runtime.

#include <vector>

#include "execution_plan.hpp"
#include "openocean/diagnostics/diagnostic.hpp"

namespace openocean {
namespace compiler {

struct ExecutionPlanValidationOptions {
    bool require_plan_identity = true;
    bool require_executor_identity = true;
    bool require_plugin_identity = true;
    bool require_mapping_provenance = true;
};

[[nodiscard]] std::vector<diagnostics::Diagnostic> validate_execution_plan(
    const ExecutionPlan& plan, const ExecutionPlanValidationOptions& options = {});

[[nodiscard]] bool execution_plan_is_valid(const ExecutionPlan& plan,
                                           const ExecutionPlanValidationOptions& options = {});

}  // namespace compiler
}  // namespace openocean
