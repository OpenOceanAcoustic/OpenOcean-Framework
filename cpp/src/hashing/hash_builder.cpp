/// @file hash_builder.cpp
/// @brief HashBuilder — xxHash 4 路并行实现。
///
/// 架构：
///   - 4 路独立 XXH64 状态，每路不同 seed（避免对称碰撞）
///   - 所有 update() 同时喂入 4 路
///   - finalize() 合并为 256 位 Digest
///
/// Seed 选择：
///   使用 π 的小数位派生的 4 个常数，确保与 xxHash 标准 seed=0 行为不同

#define XXH_INLINE_ALL  // header-only 模式，无需链接 xxhash.c
#include "xxhash.h"

#include "openocean/hashing/hash_builder.hpp"

#include <cstring>
#include <stdexcept>

namespace openocean {
namespace hashing {

namespace {
    // 4 路 seed（π * 2^k mod 2^64 的低位）
    constexpr XXH64_hash_t kSeeds[4] = {
        0x243F6A8885A308D3ULL,
        0x13198A2E03707344ULL,
        0xA4093822299F31D0ULL,
        0x082EFA98EC4E6C89ULL,
    };
}  // namespace

HashBuilder::HashBuilder() {
    for (int i = 0; i < 4; ++i) {
        auto* state = XXH64_createState();
        if (!state) throw std::bad_alloc();
        states_[i] = state;
    }
    reset();
}

HashBuilder::~HashBuilder() {
    for (int i = 0; i < 4; ++i) {
        if (states_[i]) {
            XXH64_freeState(static_cast<XXH64_state_t*>(states_[i]));
            states_[i] = nullptr;
        }
    }
}

HashBuilder::HashBuilder(HashBuilder&& other) noexcept {
    for (int i = 0; i < 4; ++i) {
        states_[i] = other.states_[i];
        other.states_[i] = nullptr;
    }
    initialized_ = other.initialized_;
}

HashBuilder& HashBuilder::operator=(HashBuilder&& other) noexcept {
    if (this != &other) {
        // 先释放自己的状态
        for (int i = 0; i < 4; ++i) {
            if (states_[i]) XXH64_freeState(static_cast<XXH64_state_t*>(states_[i]));
            states_[i] = other.states_[i];
            other.states_[i] = nullptr;
        }
        initialized_ = other.initialized_;
    }
    return *this;
}

void HashBuilder::ensure_initialized() {
    if (initialized_) return;
    for (int i = 0; i < 4; ++i) {
        XXH64_reset(static_cast<XXH64_state_t*>(states_[i]), kSeeds[i]);
    }
    initialized_ = true;
}

void HashBuilder::update(const void* data, std::size_t size_bytes) {
    if (size_bytes == 0) return;
    ensure_initialized();
    for (int i = 0; i < 4; ++i) {
        XXH64_update(static_cast<XXH64_state_t*>(states_[i]), data, size_bytes);
    }
}

void HashBuilder::update(std::uint64_t value) {
    ensure_initialized();
    for (int i = 0; i < 4; ++i) {
        XXH64_update(static_cast<XXH64_state_t*>(states_[i]), &value, sizeof(value));
    }
}

void HashBuilder::update(double value) {
    ensure_initialized();
    std::uint64_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i) {
        XXH64_update(static_cast<XXH64_state_t*>(states_[i]), &bits, sizeof(bits));
    }
}

Digest HashBuilder::finalize() {
    ensure_initialized();
    Digest d{};
    for (int i = 0; i < 4; ++i) {
        XXH64_hash_t hash = XXH64_digest(static_cast<XXH64_state_t*>(states_[i]));
        std::memcpy(d.bytes.data() + i * 8, &hash, 8);
    }
    reset();  // 自动重置，可复用
    return d;
}

void HashBuilder::reset() {
    for (int i = 0; i < 4; ++i) {
        if (states_[i]) {
            XXH64_reset(static_cast<XXH64_state_t*>(states_[i]), kSeeds[i]);
        }
    }
    initialized_ = true;  // reset 后状态已就绪
}

}  // namespace hashing
}  // namespace openocean
