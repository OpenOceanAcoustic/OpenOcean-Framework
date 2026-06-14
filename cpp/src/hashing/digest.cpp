/// @file digest.cpp
/// @brief Digest 的实现 — C++20 std::format。

#include "openocean/hashing/digest.hpp"

#include <format>

namespace openocean {
namespace hashing {

std::string Digest::to_hex() const {
    std::string result;
    result.reserve(kSize * 2);
    for (auto b : bytes) {
        result += std::format("{:02x}", static_cast<unsigned>(b));
    }
    return result;
}

Digest Digest::from_hex(const std::string& hex) {
    Digest d{};
    if (hex.size() < kSize * 2) return d;
    for (std::size_t i = 0; i < kSize; ++i) {
        d.bytes[i] = static_cast<std::uint8_t>(
            std::stoul(hex.substr(i * 2, 2), nullptr, 16));
    }
    return d;
}

std::string Digest::short_hex() const {
    return std::format("{:02x}{:02x}{:02x}{:02x}...",
        static_cast<unsigned>(bytes[0]),
        static_cast<unsigned>(bytes[1]),
        static_cast<unsigned>(bytes[2]),
        static_cast<unsigned>(bytes[3]));
}

}  // namespace hashing
}  // namespace openocean
