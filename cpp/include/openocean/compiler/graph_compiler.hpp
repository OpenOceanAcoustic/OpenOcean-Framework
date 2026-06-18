#pragma once
/// @file graph_compiler.hpp
/// @brief Blueprint Graph to ExecutionPlan compiler.

#include "execution_plan.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/types/type_registry.hpp"

#include <optional>
#include <string>
#include <vector>

namespace openocean {
namespace compiler {

struct CompileOptions {
    bool require_registered_pin_types = true;
    bool enforce_domain_order = true;
    bool require_external_input_adapters = true;
    bool enforce_streaming_contracts = true;
    std::string plan_id_prefix = "plan";
};

struct CompileResult {
    std::optional<ExecutionPlan> plan;
    std::vector<diagnostics::Diagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept;
    void add_error(std::string code,
                   std::string message,
                   std::string node_id = {},
                   std::string pin_id = {},
                   std::string field_path = {},
                   std::string suggestion = {});
};

class GraphCompiler {
public:
    GraphCompiler() = default;
    explicit GraphCompiler(types::TypeRegistry registry);

    [[nodiscard]] const types::TypeRegistry& type_registry() const noexcept;
    void set_type_registry(types::TypeRegistry registry);

    [[nodiscard]] CompileResult compile(const blueprint::Graph& graph,
                                        const CompileOptions& options = {}) const;

private:
    types::TypeRegistry registry_;
};

}  // namespace compiler
}  // namespace openocean
