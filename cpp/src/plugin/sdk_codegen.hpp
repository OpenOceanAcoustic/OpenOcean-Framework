#pragma once

#include "openocean/plugin/sdk.hpp"

namespace openocean::plugin::sdk_detail {
using OrderedJson = nlohmann::ordered_json;

[[nodiscard]] std::string safe_token(std::string_view value);

[[nodiscard]] std::string bounded_stub_token(const PluginStubDescriptor& descriptor);

[[nodiscard]] OrderedJson interface_package_entry(const contracts::PayloadSchema& schema);

[[nodiscard]] OrderedJson sdk_log_options_json(const SdkLogOptions& options);

}  // namespace openocean::plugin::sdk_detail
