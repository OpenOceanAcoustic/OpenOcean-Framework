/// @file digest.cpp
/// @brief Digest 的实现 — C++20 std::format。

#include "openocean/hashing/digest.hpp"

#include <charconv>
#include <stdexcept>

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

Result<Digest> Digest::parse_hex(std::string_view hex) {
    if (hex.size() != kSize * 2)
        return Result<Digest>::Error(ErrorCode::kParseError,
                                     "digest requires exactly 64 hexadecimal characters");
    Digest digest;
    for (std::size_t i = 0; i < kSize; ++i) {
        unsigned value = 0;
        const auto first = hex.data() + i * 2;
        const auto parsed = std::from_chars(first, first + 2, value, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != first + 2)
            return Result<Digest>::Error(ErrorCode::kParseError, "invalid hexadecimal digest");
        digest.bytes[i] = static_cast<std::uint8_t>(value);
    }
    return Result<Digest>::Ok(digest);
}
Digest Digest::from_hex(const std::string& hex) {
    auto parsed = parse_hex(hex);
    if (!parsed.ok()) throw std::invalid_argument(parsed.status().message());
    return parsed.value();
}
std::string ContentDigest::to_string() const {
    switch (algorithm) {
        case DigestAlgorithm::kSha256:
            return "sha256:" + value.to_hex();
        case DigestAlgorithm::kXxh64x4:
            return "xxh64x4:" + value.to_hex();
    }
    throw std::invalid_argument("unknown digest algorithm");
}
Result<ContentDigest> ContentDigest::parse(std::string_view text) {
    const auto separator = text.find(':');
    const auto algorithm_name = text.substr(0, separator);
    DigestAlgorithm algorithm;
    if (algorithm_name == "sha256")
        algorithm = DigestAlgorithm::kSha256;
    else if (algorithm_name == "xxh64x4")
        algorithm = DigestAlgorithm::kXxh64x4;
    else
        return Result<ContentDigest>::Error(ErrorCode::kParseError, "unknown digest algorithm");
    if (separator == std::string_view::npos)
        return Result<ContentDigest>::Error(ErrorCode::kParseError,
                                            "digest algorithm separator missing");
    auto parsed = Digest::parse_hex(text.substr(separator + 1));
    if (!parsed.ok()) return Result<ContentDigest>::Error(parsed.status());
    return Result<ContentDigest>::Ok(ContentDigest{algorithm, parsed.value()});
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
