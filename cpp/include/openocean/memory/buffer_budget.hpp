#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <vector>

#include "openocean/base/result.hpp"
namespace openocean::memory {
// Accounts immutable payload storage once, including references held outside RunContext.
class BufferBudget : public std::enable_shared_from_this<BufferBudget> {
public:
    explicit BufferBudget(std::size_t limit, std::shared_ptr<BufferBudget> parent = {})
        : limit_(limit), parent_(std::move(parent)) {
        if (!limit) throw std::invalid_argument("inline buffer budget must be finite and positive");
    }
    std::size_t used() const noexcept { return used_.load(); }
    std::size_t limit() const noexcept { return limit_; }
    using Bytes = std::vector<std::uint8_t>;
    Result<std::shared_ptr<const Bytes>> own(Bytes bytes) {
        // Acquire lifetime before reservation: stack-owned misuse cannot leak credit.
        auto self = shared_from_this();
        const auto size = bytes.size();
        if (!reserve(size))
            return Result<std::shared_ptr<const Bytes>>::Error(
                ErrorCode::kResourceExhausted,
                "PerformancePolicy inline buffer budget exceeded: requested=" +
                    std::to_string(size) + " used=" + std::to_string(used()) +
                    " limit=" + std::to_string(limit_) +
                    "; configure inline_run_bytes / inline_engine_bytes or use Artifact");
        Bytes* allocation = nullptr;
        try {
            allocation = new Bytes(std::move(bytes));
        } catch (...) {
            release(size);
            throw;
        }
        // shared_ptr calls the deleter if allocating its control block fails.
        return Result<std::shared_ptr<const Bytes>>::Ok(std::shared_ptr<const Bytes>(
            allocation, [self = std::move(self), size](const Bytes* value) {
                delete value;
                self->release(size);
            }));
    }

private:
    bool reserve(std::size_t size) noexcept {
        if (parent_ && !parent_->reserve(size)) return false;
        auto current = used_.load();
        for (;;) {
            if (size > limit_ - current) {
                if (parent_) parent_->release(size);
                return false;
            }
            if (used_.compare_exchange_weak(current, current + size)) return true;
        }
    }
    void release(std::size_t size) noexcept {
        used_.fetch_sub(size);
        if (parent_) parent_->release(size);
    }
    const std::size_t limit_;
    std::atomic<std::size_t> used_{};
    std::shared_ptr<BufferBudget> parent_;
};
}  // namespace openocean::memory
