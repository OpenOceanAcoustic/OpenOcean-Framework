#pragma once
#include "openocean/base/status.hpp"
#include <filesystem>
#include <string_view>
namespace openocean::trace::detail {
Status persist_trace(const std::filesystem::path& path, std::string_view bytes);
}  // namespace openocean::trace::detail
