#pragma once
/// @file digest.hpp
/// @brief Digest — 哈希摘要值（固定 256 位）。
///
/// 提供安全比较、十六进制串化和跨平台一致性保证。

#include <cstdint>
#include <string>
#include <array>

namespace openocean {
namespace hashing {

/// @brief 256 位（32 字节）哈希摘要。
///
/// 底层算法在 HashBuilder 中选择（默认 xxHash128 → 通过哈希组合扩展为 256 位，
/// 或直接使用 BLAKE3 的 256 位输出）。
struct Digest {
    static constexpr std::size_t kSize = 32;  ///< 32 字节 = 256 位
    std::array<std::uint8_t, kSize> bytes{};

    /// @brief 转换为十六进制字符串（64 个字符）。
    [[nodiscard]] std::string to_hex() const;

    /// @brief 从十六进制字符串解析。
    [[nodiscard]] static Digest from_hex(const std::string& hex);

    // 比较运算符
    [[nodiscard]] bool operator==(const Digest& rhs) const noexcept {
        return bytes == rhs.bytes;
    }
    [[nodiscard]] bool operator!=(const Digest& rhs) const noexcept {
        return !(*this == rhs);
    }

    /// @brief 可打印的简短表示（前 8 个 hex 字符 + "..."）。
    [[nodiscard]] std::string short_hex() const;
};

}  // namespace hashing
}  // namespace openocean
