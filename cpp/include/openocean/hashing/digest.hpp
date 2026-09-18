#pragma once
/// @file digest.hpp
/// @brief Digest — 哈希摘要值（固定 256 位）。
///
/// 提供安全比较、十六进制串化和跨平台一致性保证。

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "openocean/base/result.hpp"

namespace openocean {
namespace hashing {

/// @brief 256 位（32 字节）哈希摘要。
///
/// Raw bytes only. Use ContentDigest at boundaries that carry an algorithm identity.
struct Digest {
    static constexpr std::size_t kSize = 32;  ///< 32 字节 = 256 位
    std::array<std::uint8_t, kSize> bytes{};

    /// @brief 转换为十六进制字符串（64 个字符）。
    [[nodiscard]] std::string to_hex() const;

    /// @brief 从十六进制字符串解析。
    [[nodiscard]] static Result<Digest> parse_hex(std::string_view hex);
    [[nodiscard]] static Digest from_hex(const std::string& hex);

    // 比较运算符
    [[nodiscard]] bool operator==(const Digest& rhs) const noexcept { return bytes == rhs.bytes; }
    [[nodiscard]] bool operator!=(const Digest& rhs) const noexcept { return !(*this == rhs); }

    /// @brief 可打印的简短表示（前 8 个 hex 字符 + "..."）。
    [[nodiscard]] std::string short_hex() const;
};

enum class DigestAlgorithm { kSha256, kXxh64x4 };

struct ContentDigest {
    DigestAlgorithm algorithm;
    Digest value;
    [[nodiscard]] std::string to_string() const;
    [[nodiscard]] static Result<ContentDigest> parse(std::string_view text);
    [[nodiscard]] bool operator==(const ContentDigest&) const = default;
};

}  // namespace hashing
}  // namespace openocean
