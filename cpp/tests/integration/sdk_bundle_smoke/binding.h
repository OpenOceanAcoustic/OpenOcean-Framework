#pragma once

#include "openocean/plugin/sdk.hpp"

namespace openocean::sdk_smoke {

struct SmokeRequest {
    std::int64_t lhs = 0;
    std::int64_t rhs = 0;
};

struct SmokeResponse {
    std::int64_t result = 0;
};

template <class Archive>
void openocean_codec(Archive& archive, SmokeRequest& value) {
    archive.field("lhs", value.lhs);
    archive.field("rhs", value.rhs);
}

template <class Archive>
void openocean_codec(Archive& archive, SmokeResponse& value) {
    archive.field("result", value.result);
}

[[nodiscard]] plugin::CppModelPluginDefinition<SmokeRequest, SmokeResponse> build_smoke_plugin();

}  // namespace openocean::sdk_smoke
