#pragma once
#include "openocean/python/python_worker.hpp"
namespace openocean::python::detail {
[[nodiscard]] Result<PythonDataRef> python_input_for_node(const PythonWorkerOptions& options,
                                                          const compiler::PlanNode& node,
                                                          runtime::RunContext& context);
[[nodiscard]] std::filesystem::path python_artifact_candidate_path(const PythonWorkerSpec& spec,
                                                                   const PythonDataRef& ref);
[[nodiscard]] Result<std::uint64_t> python_artifact_file_size(const std::filesystem::path& path,
                                                              std::string_view field_path);
[[nodiscard]] Result<std::string> python_artifact_file_digest(const std::filesystem::path& path,
                                                              std::string_view field_path);
[[nodiscard]] std::string python_artifact_digest_text(const PythonDataRef& ref);
[[nodiscard]] std::string python_artifact_media_type(const PythonDataRef& ref);
[[nodiscard]] Result<artifact::ArtifactDescriptor> python_artifact_descriptor_for_data_ref(
    const PythonDataRef& ref, const PythonWorkerSpec& spec, const compiler::PlanNode& node,
    std::string_view output_pin_id, std::string_view effective_cache_identity,
    std::string_view field_path);
[[nodiscard]] Result<DataPayload> runtime_payload_for_data_ref(
    const PythonDataRef& ref, const PythonWorkerSpec& spec, const compiler::PlanNode& node,
    std::string_view output_pin_id, std::string_view effective_cache_identity,
    std::string_view field_path);
}  // namespace openocean::python::detail
