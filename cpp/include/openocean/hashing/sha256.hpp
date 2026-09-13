#pragma once
#include <string>
#include <string_view>
namespace openocean::hashing {
// SHA-256 of exact bytes, prefixed with "sha256:". No JSON reserialization.
[[nodiscard]] std::string sha256(std::string_view bytes);
}  // namespace openocean::hashing
