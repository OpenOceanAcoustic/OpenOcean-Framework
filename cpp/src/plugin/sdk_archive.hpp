#pragma once

#include "openocean/plugin/sdk.hpp"

namespace openocean::plugin::sdk_detail {

[[nodiscard]] Result<std::filesystem::path> extract_apkg_archive(
    const std::filesystem::path& archive_path);

}  // namespace openocean::plugin::sdk_detail
