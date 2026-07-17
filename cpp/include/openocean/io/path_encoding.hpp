#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace openocean::io {

// Persist paths as UTF-8 regardless of the Windows process code page.
[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view value);
[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& value);

}  // namespace openocean::io
