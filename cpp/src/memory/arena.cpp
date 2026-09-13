/// @file arena.cpp
/// @brief Arena 线性分配器的实现。

#include "openocean/memory/arena.hpp"

#include <cstdlib>

namespace openocean {
namespace memory {

Arena::Arena(std::size_t block_size) : block_size_(block_size) {
    // 预分配第一个块
    blocks_.push_back(std::make_unique<char[]>(block_size_));
    current_offset_ = 0;
}

Arena::~Arena() = default;

Arena::Arena(Arena&& other) noexcept
    : block_size_(other.block_size_),
      used_(other.used_),
      peak_(other.peak_),
      total_allocs_(other.total_allocs_),
      blocks_(std::move(other.blocks_)),
      current_offset_(other.current_offset_),
      large_blocks_(std::move(other.large_blocks_)) {
    other.used_ = 0;
    other.current_offset_ = 0;
}

Arena& Arena::operator=(Arena&& other) noexcept {
    if (this != &other) {
        block_size_ = other.block_size_;
        used_ = other.used_;
        peak_ = other.peak_;
        total_allocs_ = other.total_allocs_;
        blocks_ = std::move(other.blocks_);
        current_offset_ = other.current_offset_;
        large_blocks_ = std::move(other.large_blocks_);
        other.used_ = 0;
        other.current_offset_ = 0;
    }
    return *this;
}

BufferView Arena::allocate(std::size_t bytes, std::size_t alignment) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (bytes == 0) {
        return BufferView{};
    }

    // 对齐检查：alignment 必须是 2 的幂
    if ((alignment & (alignment - 1)) != 0) {
        return BufferView{};  // 非法对齐
    }

    // 大对象（超出 block_size_）：单独分配内存块
    if (bytes > block_size_) {
        auto large = std::make_unique<char[]>(bytes + alignment);
        void* raw = large.get();
        std::size_t space = bytes + alignment;
        void* aligned = std::align(alignment, bytes, raw, space);

        large_blocks_.push_back(std::move(large));
        used_ += bytes;
        if (used_ > peak_) peak_ = used_;
        ++total_allocs_;

        return BufferView{aligned, bytes};
    }

    // 在当前活跃块中分配
    char* base = blocks_.back().get();
    void* raw = base + current_offset_;
    std::size_t remaining = block_size_ - current_offset_;
    void* aligned = std::align(alignment, bytes, raw, remaining);

    if (aligned == nullptr) {
        // 当前块空间不足，分配新块
        blocks_.push_back(std::make_unique<char[]>(block_size_));
        current_offset_ = 0;
        base = blocks_.back().get();
        raw = base;
        remaining = block_size_;
        aligned = std::align(alignment, bytes, raw, remaining);

        if (aligned == nullptr) {
            return BufferView{};  // 单个块都无法满足的对齐+大小
        }
    }

    current_offset_ = static_cast<std::size_t>(static_cast<char*>(aligned) - base +
                                               static_cast<std::ptrdiff_t>(bytes));
    used_ += bytes;
    if (used_ > peak_) peak_ = used_;
    ++total_allocs_;

    return BufferView{aligned, bytes};
}

AllocationStats Arena::stats() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    AllocationStats s;
    s.bytes_allocated = used_;
    s.peak_bytes = peak_;
    s.allocation_count = 0;  // Arena 不追踪活跃分配数
    s.total_allocations = total_allocs_;
    return s;
}

void Arena::reset() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    // 保留第一个块，重置偏移
    blocks_.erase(blocks_.begin() + 1, blocks_.end());
    current_offset_ = 0;
    used_ = 0;
    total_allocs_ = 0;
    large_blocks_.clear();
}

}  // namespace memory
}  // namespace openocean
