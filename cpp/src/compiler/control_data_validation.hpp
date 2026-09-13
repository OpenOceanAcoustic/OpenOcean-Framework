#pragma once

#include <string>
#include <vector>

#include "openocean/blueprint/graph.hpp"
#include "openocean/diagnostics/diagnostic.hpp"

namespace openocean::compiler::detail {
// Shared by authoring compilation and the untrusted serialized-plan gate.
// Checks successful production and FIFO Sequence sibling ordering separately
// from control dominance; failure routes never imply output availability.
[[nodiscard]] std::vector<diagnostics::Diagnostic> validate_control_data(
    const blueprint::Graph& graph, const std::string& entry);
}  // namespace openocean::compiler::detail
