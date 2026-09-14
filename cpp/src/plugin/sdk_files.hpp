#pragma once

#include "openocean/plugin/sdk.hpp"

namespace openocean::plugin::sdk_detail {

[[nodiscard]] bool contains_nul(std::string_view value) noexcept;

[[nodiscard]] std::string rel_string(const std::filesystem::path& path);

[[nodiscard]] bool unsafe_relative_path(const std::filesystem::path& path);

[[nodiscard]] bool path_is_within(const std::filesystem::path& candidate,
                                  const std::filesystem::path& root);

[[nodiscard]] bool path_is_under_logs(const std::filesystem::path& path);

[[nodiscard]] std::string digest_text(std::string_view content);

[[nodiscard]] std::string digest_file(const std::filesystem::path& path);

[[nodiscard]] std::string read_binary_file_content(const std::filesystem::path& path);

[[nodiscard]] std::string package_digest(const std::map<std::string, std::string>& file_digests);

[[nodiscard]] Status write_text_file(const std::filesystem::path& path, std::string_view content);

[[nodiscard]] Status write_generated_file(const std::filesystem::path& root,
                                          const GeneratedFile& file);

[[nodiscard]] Result<std::string> read_text_file(const std::filesystem::path& path,
                                                 std::string field_path,
                                                 std::size_t max_bytes = 16U * 1024U * 1024U);

}  // namespace openocean::plugin::sdk_detail
