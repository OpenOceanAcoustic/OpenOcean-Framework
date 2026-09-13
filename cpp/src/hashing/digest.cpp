/// @file digest.cpp
/// @brief Digest 的实现 — C++20 std::format。

#include "openocean/hashing/digest.hpp"

#if __has_include(<format>)
#include <format>
#define OO_HAS_FORMAT 1
#else
#include <iomanip>
#include <sstream>
#define OO_HAS_FORMAT 0
#endif

namespace openocean {
namespace hashing {

std::string Digest::to_hex() const {
    std::string result;
    result.reserve(kSize * 2);
#if OO_HAS_FORMAT
    for (auto b : bytes) {
        result += std::format("{:02x}", static_cast<unsigned>(b));
    }
#else
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (auto b : bytes) oss << std::setw(2) << static_cast<unsigned>(b);
    result = oss.str();
#endif
    return result;
}

Digest Digest::from_hex(const std::string& hex) {
    Digest d{};
    if (hex.size() < kSize * 2) return d;
    for (std::size_t i = 0; i < kSize; ++i) {
        d.bytes[i] = static_cast<std::uint8_t>(std::stoul(hex.substr(i * 2, 2), nullptr, 16));
    }
    return d;
}

std::string Digest::short_hex() const {
#if OO_HAS_FORMAT
    return std::format("{:02x}{:02x}{:02x}{:02x}...", static_cast<unsigned>(bytes[0]),
                       static_cast<unsigned>(bytes[1]), static_cast<unsigned>(bytes[2]),
                       static_cast<unsigned>(bytes[3]));
#else
    std::ostringstream oss;
    oss << std::hex << std::setfill('0') << std::setw(2) << static_cast<unsigned>(bytes[0])
        << std::setw(2) << static_cast<unsigned>(bytes[1]) << std::setw(2)
        << static_cast<unsigned>(bytes[2]) << std::setw(2) << static_cast<unsigned>(bytes[3])
        << "...";
    return oss.str();
#endif
}

}  // namespace hashing
}  // namespace openocean
