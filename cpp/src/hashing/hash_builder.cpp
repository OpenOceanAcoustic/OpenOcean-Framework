/// @file hash_builder.cpp
/// @brief HashBuilder — xxHash 4 路并行 + 跨平台规范字节序。
///
/// P0 修复：
///   - update_canonical_u64(): 大端序（网络字节序）写入，确保跨平台一致。
///   - update_canonical_f64(): 规范化双精度浮点（正零/负零统一，NaN 统一）。
///   - 旧的 update(uint64_t)/update(double) 已移除，避免误用本机字节序。

#define XXH_INLINE_ALL
#include "xxhash.h"

#include "openocean/hashing/hash_builder.hpp"

#include <cstring>
#include <limits>
#include <stdexcept>

namespace openocean {
namespace hashing {

namespace {
    constexpr XXH64_hash_t kSeeds[4] = {
        0x243F6A8885A308D3ULL,
        0x13198A2E03707344ULL,
        0xA4093822299F31D0ULL,
        0x082EFA98EC4E6C89ULL,
    };
}  // namespace

// ---------------------------------------------------------------------------
// 构造/析构/移动
// ---------------------------------------------------------------------------

HashBuilder::HashBuilder() {
    for (std::size_t i = 0; i < 4; ++i) {
        auto* state = XXH64_createState();
        if (!state) throw std::bad_alloc();
        states_[i] = state;
    }
    reset();
}

HashBuilder::~HashBuilder() {
    for (std::size_t i = 0; i < 4; ++i) {
        if (states_[i]) {
            XXH64_freeState(static_cast<XXH64_state_t*>(states_[i]));
            states_[i] = nullptr;
        }
    }
}

HashBuilder::HashBuilder(HashBuilder&& other) noexcept {
    for (std::size_t i = 0; i < 4; ++i) {
        states_[i] = other.states_[i];
        other.states_[i] = nullptr;
    }
    initialized_ = other.initialized_;
}

HashBuilder& HashBuilder::operator=(HashBuilder&& other) noexcept {
    if (this != &other) {
        for (std::size_t i = 0; i < 4; ++i) {
            if (states_[i]) XXH64_freeState(static_cast<XXH64_state_t*>(states_[i]));
            states_[i] = other.states_[i];
            other.states_[i] = nullptr;
        }
        initialized_ = other.initialized_;
    }
    return *this;
}

// ---------------------------------------------------------------------------
// 内部
// ---------------------------------------------------------------------------

void HashBuilder::ensure_initialized() {
    if (initialized_) return;
    for (std::size_t i = 0; i < 4; ++i) {
        XXH64_reset(static_cast<XXH64_state_t*>(states_[i]), kSeeds[i]);
    }
    initialized_ = true;
}

void HashBuilder::u64_to_be(std::uint64_t value, std::uint8_t out[8]) {
    // 大端序（网络字节序）：跨平台一致
    out[0] = static_cast<std::uint8_t>((value >> 56) & 0xFF);
    out[1] = static_cast<std::uint8_t>((value >> 48) & 0xFF);
    out[2] = static_cast<std::uint8_t>((value >> 40) & 0xFF);
    out[3] = static_cast<std::uint8_t>((value >> 32) & 0xFF);
    out[4] = static_cast<std::uint8_t>((value >> 24) & 0xFF);
    out[5] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
    out[6] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    out[7] = static_cast<std::uint8_t>(value & 0xFF);
}

// ---------------------------------------------------------------------------
// 公开接口
// ---------------------------------------------------------------------------

void HashBuilder::update(const void* data, std::size_t size_bytes) {
    if (size_bytes == 0) return;
    ensure_initialized();
    for (std::size_t i = 0; i < 4; ++i) {
        XXH64_update(static_cast<XXH64_state_t*>(states_[i]), data, size_bytes);
    }
}

void HashBuilder::update_canonical_u64(std::uint64_t value) {
    ensure_initialized();
    std::uint8_t be[8];
    u64_to_be(value, be);
    for (std::size_t i = 0; i < 4; ++i) {
        XXH64_update(static_cast<XXH64_state_t*>(states_[i]), be, 8);
    }
}

void HashBuilder::update_canonical_f64(double value) {
    // 规范化双精度浮点：
    //   1. +0.0 和 −0.0 统一为 +0.0（否则 memcpy 得到不同位模式）
    //   2. NaN 统一为规范的正 signalling NaN (0x7FF4000000000000)
    //   3. 非 NaN/零：保留 IEEE 754 位模式
    if (value == 0.0) {
        value = 0.0;  // −0.0 → +0.0
    }
    if (value != value) {  // NaN check (NaN != NaN)
        // 统一 NaN 模式：正 quiet NaN
        value = std::numeric_limits<double>::quiet_NaN();
    }

    std::uint64_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    update_canonical_u64(bits);
}

Digest HashBuilder::finalize() {
    ensure_initialized();
    Digest d{};
    for (std::size_t i = 0; i < 4; ++i) {
        XXH64_hash_t hash = XXH64_digest(static_cast<XXH64_state_t*>(states_[i]));
        std::memcpy(d.bytes.data() + i * 8, &hash, 8);
    }
    reset();
    return d;
}

void HashBuilder::reset() {
    for (std::size_t i = 0; i < 4; ++i) {
        if (states_[i]) {
            XXH64_reset(static_cast<XXH64_state_t*>(states_[i]), kSeeds[i]);
        }
    }
    initialized_ = true;
}

}  // namespace hashing
}  // namespace openocean
