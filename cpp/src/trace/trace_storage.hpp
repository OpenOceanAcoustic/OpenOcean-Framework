#pragma once
#include "openocean/base/result.hpp"
#include <istream>
#include <cstdint>
#include <filesystem>
#include <string_view>
namespace openocean::trace::detail {
Result<std::string> read_trace_bytes(std::istream& input, std::uint64_t max_bytes);
Status persist_trace(const std::filesystem::path& path, std::string_view bytes);
}  // namespace openocean::trace::detail
