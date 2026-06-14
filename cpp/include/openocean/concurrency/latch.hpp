#pragma once
/// @file latch.hpp
/// @brief Latch — 倒计数同步原语（std::latch 的 C++17 兼容实现）。
///
/// 用于等待多个任务完成后统一继续（如 DAG 执行结束、阶段同步）。

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <mutex>

namespace openocean {
namespace concurrency {

/// @brief 一次性倒计数同步屏障。
///
/// 使用方式：
///   主线程创建 Latch(4)。
///   4 个 worker 线程各自调用 count_down() 然后继续执行。
///   主线程调用 wait() 阻塞直到计数归零。
///
/// 与 std::barrier 的区别：Latch 是一次性的，不可重用。
class Latch {
public:
    /// @brief 构造，设置初始计数。
    explicit Latch(std::ptrdiff_t count) noexcept
        : count_(count) {}

    // 禁止拷贝和移动
    Latch(const Latch&) = delete;
    Latch& operator=(const Latch&) = delete;
    Latch(Latch&&) = delete;
    Latch& operator=(Latch&&) = delete;

    /// @brief 倒计数 1。
    /// 当计数归零时唤醒所有等待线程。
    void count_down(std::ptrdiff_t n = 1) noexcept {
        auto prev = count_.fetch_sub(n, std::memory_order_release);
        if (prev == n) {
            // 最后一个到达者：通知所有等待者
            std::lock_guard<std::mutex> lock(mutex_);
            cv_.notify_all();
        }
    }

    /// @brief 阻塞等待计数归零。
    void wait() const noexcept {
        // 快速路径：计数已归零
        if (count_.load(std::memory_order_acquire) <= 0) return;

        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [this] {
            return count_.load(std::memory_order_acquire) <= 0;
        });
    }

    /// @brief 尝试等待：如果计数已归零返回 true，否则立即返回 false。
    [[nodiscard]] bool try_wait() const noexcept {
        return count_.load(std::memory_order_acquire) <= 0;
    }

    /// @brief 当前计数。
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
