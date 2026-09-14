#pragma once
#include <cstddef>
#include <filesystem>
#include <string>

#include "openocean/base/result.hpp"

namespace openocean::io {
// Reads at most max_bytes + one probe byte; never trusts an earlier file size.
[[nodiscard]] Result<std::string> read_text_file_bounded(const std::filesystem::path& path,
                                                         std::size_t max_bytes = 16U * 1024U *
                                                                                 1024U);
}  // namespace openocean::io
