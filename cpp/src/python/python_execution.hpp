#pragma once
#include "openocean/python/python_worker.hpp"
namespace openocean::python::detail {
[[nodiscard]] std::string status_code_for_python_status(const Status& status);
void emit_python_diagnostic(runtime::RunContext& context, const compiler::PlanNode& node,
                            const Status& status);
void emit_worker_diagnostics(runtime::RunContext& context, const compiler::PlanNode& node,
                             const std::vector<diagnostics::Diagnostic>& diagnostics);
[[nodiscard]] const compiler::PlanPinContract* find_output_pin(
    const compiler::PlanNode& node, std::string_view output_pin_id) noexcept;
[[nodiscard]] std::optional<PythonWorkerSpec> spec_for_node(const PythonWorkerOptions& options,
                                                            const compiler::PlanNode& node);
[[nodiscard]] std::vector<runtime::ExecutorKey> python_manifest_ids(
    const PythonWorkerOptions& options);
[[nodiscard]] std::map<std::string, std::string> python_node_provenance_attributes(
    const PythonWorkerSpec& spec, const PythonResolvedEnvironment& resolved_environment,
    std::string_view effective_cache_identity);
[[nodiscard]] std::map<std::string, std::string> python_output_provenance_attributes(
    const std::string& pin_id, const PythonDataRef& ref);
[[nodiscard]] std::string first_non_empty_line(std::string_view text);
}  // namespace openocean::python::detail
