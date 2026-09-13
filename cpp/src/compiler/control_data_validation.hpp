#pragma once

#include "openocean/blueprint/graph.hpp"
#include "openocean/diagnostics/diagnostic.hpp"

#include <string>
#include <vector>

namespace openocean::compiler::detail {
// Shared by authoring compilation and the untrusted serialized-plan gate.
[[nodiscard]] std::vector<diagnostics::Diagnostic> validate_control_data(
    const blueprint::Graph& graph, const std::string& entry);
}
