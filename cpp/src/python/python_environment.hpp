#pragma once
#include "openocean/python/python_worker.hpp"
namespace openocean::python::detail {
[[nodiscard]] PythonEnvironmentSpec effective_environment_spec(const PythonWorkerSpec& spec);
[[nodiscard]] char path_list_separator() noexcept;
void hash_text(std::uint64_t& hash, std::string_view text) noexcept;
[[nodiscard]] std::string hex64(std::uint64_t value);
[[nodiscard]] std::filesystem::path canonical_existing_path(const std::filesystem::path& path);
[[nodiscard]] std::string join_path_entries(const std::vector<std::filesystem::path>& paths);
void prepend_environment_path(std::unordered_map<std::string, std::string>& environment,
                              std::string key, const std::vector<std::filesystem::path>& paths);
[[nodiscard]] std::string environment_fingerprint(const PythonResolvedEnvironment& environment);
[[nodiscard]] std::string join_u64_vector(const std::vector<std::uint64_t>& values);
[[nodiscard]] Status validate_environment_map(
    const std::unordered_map<std::string, std::string>& environment, std::string_view field_path);
[[nodiscard]] Status validate_environment_path_entries(
    const std::vector<std::filesystem::path>& entries, std::string_view field_path);
}  // namespace openocean::python::detail
