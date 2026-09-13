#pragma once
#include "openocean/python/python_worker.hpp"
namespace openocean::python::detail {
[[nodiscard]] std::string owned(std::string_view value);
[[nodiscard]] Status python_error(ErrorCode code, std::string message, std::string field_path,
                                  std::string suggestion);
[[nodiscard]] bool contains_nul(std::string_view text) noexcept;
[[nodiscard]] bool parse_json_payload(const DataPayload& payload);
[[nodiscard]] bool path_has_parent_ref(const std::filesystem::path& path);
[[nodiscard]] bool path_has_nul(const std::filesystem::path& path);
[[nodiscard]] std::filesystem::path normalized_absolute(std::filesystem::path path);
[[nodiscard]] bool path_inside_root(const std::filesystem::path& candidate,
                                    const std::filesystem::path& root);
[[nodiscard]] std::string payload_to_string(const DataPayload& payload);
[[nodiscard]] DataPayload string_to_payload(std::string_view text);
}  // namespace openocean::python::detail
