#pragma once
#include "openocean/python/python_worker.hpp"
namespace openocean::python::detail {
[[nodiscard]] diagnostics::Severity severity_from_string(std::string_view text) noexcept;
[[nodiscard]] nlohmann::json diagnostic_to_json(const diagnostics::Diagnostic& diagnostic);
[[nodiscard]] diagnostics::Diagnostic diagnostic_from_json(const nlohmann::json& j);
[[nodiscard]] Result<nlohmann::json> data_ref_to_json_checked(const PythonDataRef& ref,
                                                              std::string_view field_path);
[[nodiscard]] Result<PythonDataRef> data_ref_from_json_checked(const nlohmann::json& j,
                                                               std::string_view field_path);
[[nodiscard]] Status validate_protocol(std::string_view protocol, std::string_view field_path);
[[nodiscard]] PythonPipeContract effective_pipe_contract(const PythonWorkerSpec& spec);
[[nodiscard]] Status validate_data_ref_basic(const PythonDataRef& ref,
                                             std::string_view field_path);
}
