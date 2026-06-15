#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <mutex>

namespace openocean {
namespace concurrency {

class Latch {
public:
    explicit Latch(std::ptrdiff_t count) noexcept
        : count_(count) {}

    Latch(const Latch&) = delete;
    Latch& operator=(const Latch&) = delete;
    Latch(Latch&&) = delete;
    Latch& operator=(Latch&&) = delete;

    void count_down(std::ptrdiff_t n = 1) noexcept {
        auto prev = count_.fetch_sub(n, std::memory_order_release);
        if (prev == n) {
            std::lock_guard<std::mutex> lock(mutex_);
            cv_.notify_all();
        }
    }

    void wait() const noexcept {
        if (count_.load(std::memory_order_acquire) <= 0) return;

        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [this] {
            return count_.load(std::memory_order_acquire) <= 0;
        });
    }

    [[nodiscard]] bool try_wait() const noexcept {
        return count_.load(std::memory_order_acquire) <= 0;
    }

    [[nodiscard]] std::ptrdiff_t count() const noexcept {
        return count_.load(std::memory_order_acquire);
    }

private:
    std::atomic<std::ptrdiff_t> count_;
    mutable std::mutex mutex_;
    mutable std::condition_variable cv_;
};

}  // namespace concurrency
}  // namespace openocean
