#pragma once
#include <nlohmann/json.hpp>

#include "openocean/base/status.hpp"
#include "openocean/hashing/hash_builder.hpp"

namespace openocean::hashing {
// Type-tagged, length-prefixed values; object keys sorted, array order preserved.
// Positive signed/unsigned integers share semantics; floating values remain distinct.
// Depth <= 64 and nodes <= 1,048,576. Discard the builder if this returns an error.
[[nodiscard]] Status append_semantic_value(HashBuilder& builder, const nlohmann::json& value);
}  // namespace openocean::hashing
