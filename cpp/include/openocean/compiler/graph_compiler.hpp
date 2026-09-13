#pragma once
/// @file graph_compiler.hpp
/// @brief Blueprint Graph to ExecutionPlan compiler.

#include "execution_plan.hpp"
#include "openocean/blueprint/document.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/contracts/adapter_contract.hpp"
#include "openocean/contracts/field_binding.hpp"
#include "openocean/contracts/payload_schema.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/types/type_registry.hpp"

#include <optional>
#include <map>
#include <string>
#include <vector>

namespace openocean {
namespace compiler {

struct CompileFieldBindingSpec {
    std::string edge_id;
    contracts::FieldBinding binding;
};

struct CompileOptions {
    bool require_registered_pin_types = true;
    bool require_external_input_adapters = true;
    bool enforce_streaming_contracts = true;
    bool enforce_payload_contracts = false;
    bool lossy_adapter_confirmed = false;
    std::string plan_id_prefix = "plan";
    std::vector<contracts::PayloadSchema> payload_schemas;
    std::vector<contracts::AdapterManifest> adapters;
    std::vector<CompileFieldBindingSpec> field_bindings;
};

struct CompileConnectionResult {
    std::string edge_id;
    std::string from_node_id;
    std::string from_pin_id;
    std::string to_node_id;
    std::string to_pin_id;
    PlanConnectionResolution resolution = PlanConnectionResolution::kUnknown;
    std::string adapter_id;
};

struct CompileResult {
    std::optional<ExecutionPlan> plan;
    std::vector<diagnostics::Diagnostic> diagnostics;
    std::vector<CompileConnectionResult> connections;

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

    // Authoritative structural/type/schema checks for edit transactions. Missing
    // inputs and unfinished control flow remain saveable until run preparation.
    [[nodiscard]] std::vector<diagnostics::Diagnostic> validate_edit(
        const blueprint::Graph& graph, const CompileOptions& options = {}) const;

    [[nodiscard]] CompileResult compile(const blueprint::Graph& graph,
                                        const CompileOptions& options = {}) const;
    [[nodiscard]] CompileResult compile(const blueprint::BlueprintDocument& document,
                                        const CompileOptions& options = {}) const;

private:
    [[nodiscard]] CompileResult compile_graph(
        const blueprint::Graph& graph,
        const CompileOptions& options,
        const std::map<std::string, nlohmann::json>* node_payloads) const;

    types::TypeRegistry registry_;
};

}  // namespace compiler
}  // namespace openocean
