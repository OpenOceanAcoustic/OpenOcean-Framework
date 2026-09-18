#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
namespace openocean::hashing {
class Sha256 {
public:
    void update(std::span<const std::uint8_t> bytes);
    [[nodiscard]] std::string finalize() const;

private:
    void compress(const std::uint8_t* block);
    std::array<std::uint32_t, 8> state_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::array<std::uint8_t, 64> pending_{};
    std::size_t pending_size_{};
    std::uint64_t size_{};
};
// SHA-256 of exact bytes, prefixed with "sha256:". No JSON reserialization.
[[nodiscard]] std::string sha256(std::string_view bytes);
}  // namespace openocean::hashing
