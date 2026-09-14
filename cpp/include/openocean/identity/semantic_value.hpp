#pragma once
#include <nlohmann/json.hpp>
#include <string_view>

#include "openocean/base/result.hpp"
#include "openocean/hashing/digest.hpp"
namespace openocean::identity {
// One versioned, typed semantic encoding. Display strings are never identities.
[[nodiscard]] Result<hashing::Digest> fingerprint_value(std::string_view domain,
                                                        const nlohmann::json& value);
}  // namespace openocean::identity
