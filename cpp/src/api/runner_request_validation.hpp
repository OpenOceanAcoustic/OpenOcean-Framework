#pragma once
#include "openocean/api/runner.hpp"
namespace openocean::api::detail {
// One request contract shared by preparation and Runner execution. Checks do not
// compile a graph, allocate worker leases, or invoke node executors.
[[nodiscard]] std::vector<diagnostics::Diagnostic> validate_run_request(
    const RunnerRequest& request);
}  // namespace openocean::api::detail
