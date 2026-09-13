#pragma once
#include "openocean/cache/fingerprint.hpp"

namespace openocean::compiler {
struct ExecutionPlan;
}
namespace openocean::cache {
/// Versioned semantic identity for an immutable compiled execution plan.
[[nodiscard]] Result<Fingerprint> fingerprint_execution_plan(const compiler::ExecutionPlan& plan);
}  // namespace openocean::cache
