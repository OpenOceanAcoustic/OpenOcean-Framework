#pragma once
#include <optional>
#include <string>

#include "openocean/base/result.hpp"
#include "openocean/runtime/run_context.hpp"

namespace openocean::runtime::detail {
// Optional, explicit presentation transport. Never infers domain physics from fields.
Result<std::optional<std::string>> persist_scalar_grid_preview(
    const RunContext::DataPayload& payload, const std::filesystem::path& snapshot_path);
}  // namespace openocean::runtime::detail
