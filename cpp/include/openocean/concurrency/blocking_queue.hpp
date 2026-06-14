#pragma once
/// @file blocking_queue.hpp
/// @brief BlockingQueue<T> — 有界阻塞队列（MPMC 多生产者多消费者）。
///
/// 用于 M08 Command Runtime 的外部进程通信、M09 Python Worker 桥接消息传递。
///
/// 特性：
///   - 有界容量（超出阻塞或返回错误）
///   - MPMC 线程安全（mutex + condition_variable）
///   - 优雅关闭（close 后不再接受新元素，已入队元素仍可取出）
///   - 可配置超时
///
/// 使用示例：
/// @code
///   BlockingQueue<int> queue(64);
///   queue.push(42);                     // 阻塞直到有空位
///   auto val = queue.pop();             // 阻塞直到有元素
///   queue.close();                      // 优雅关闭
/// @endcode

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>
#include <utility>

namespace openocean {
namespace concurrency {

template <typename T>
class BlockingQueue {
public:
    /// @brief 构造有界队列。
    /// @param capacity 最大容量（0 = 无限制，不推荐）。
    explicit BlockingQueue(std::size_t capacity = 1024)
        : capacity_(capacity == 0 ? static_cast<std::size_t>(-1) : capacity) {}

    // 禁止拷贝和移动
    BlockingQueue(const BlockingQueue&) = delete;
    BlockingQueue& operator=(const BlockingQueue&) = delete;
    BlockingQueue(BlockingQueue&&) = delete;
    BlockingQueue& operator=(BlockingQueue&&) = delete;

    // -------------------------------------------------------------------------
    // 写入
    // -------------------------------------------------------------------------

    /// @brief 阻塞入队（直到有空位或队列关闭）。
    /// @return true 入队成功，false 队列已关闭。
    [[nodiscard]] bool push(T value) {
        std::unique_lock<std::mutex> lock(mutex_);
        not_full_.wait(lock, [this] {
            return deque_.size() < capacity_ || closed_;
        });
        if (closed_) return false;
        deque_.push_back(std::move(value));
        not_empty_.notify_one();
        return true;
    }

    /// @brief 尝试入队（非阻塞）。
    /// @return true 入队成功，false 队列满或已关闭。
    [[nodiscard]] bool try_push(T value) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (closed_ || deque_.size() >= capacity_) return false;
        deque_.push_back(std::move(value));
        not_empty_.notify_one();
        return true;
    }

    /// @brief 带超时的阻塞入队。
    /// @return true 入队成功，false 超时或已关闭。
    template <typename Rep, typename Period>
    [[nodiscard]] bool push_for(T value,
                                 const std::chrono::duration<Rep, Period>& timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!not_full_.wait_for(lock, timeout, [this] {
            return deque_.size() < capacity_ || closed_;
        })) {
            return false;  // 超时
        }
        if (closed_) return false;
        deque_.push_back(std::move(value));
        not_empty_.notify_one();
        return true;
    }

    // -------------------------------------------------------------------------
    // 读取
    // -------------------------------------------------------------------------

    /// @brief 阻塞出队（直到有元素或队列关闭且为空）。
    /// @return 元素值，如果队列关闭且为空则返回 std::nullopt。
    [[nodiscard]] std::optional<T> pop() {
        std::unique_lock<std::mutex> lock(mutex_);
        not_empty_.wait(lock, [this] {
            return !deque_.empty() || closed_;
        });
        if (deque_.empty()) return std::nullopt;  // 关闭且空
        T value = std::move(deque_.front());
        deque_.pop_front();
        not_full_.notify_one();
        return std::optional<T>(std::move(value));
    }

    /// @brief 尝试出队（非阻塞）。
    /// @return 元素值或 std::nullopt。
    [[nodiscard]] std::optional<T> try_pop() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (deque_.empty()) return std::nullopt;
        T value = std::move(deque_.front());
        deque_.pop_front();
        not_full_.notify_one();
        return std::optional<T>(std::move(value));
    }

    /// @brief 带超时的阻塞出队。
    template <typename Rep, typename Period>
    [[nodiscard]] std::optional<T> pop_for(
        const std::chrono::duration<Rep, Period>& timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!not_empty_.wait_for(lock, timeout, [this] {
            return !deque_.empty() || closed_;
        })) {
            return std::nullopt;  // 超时
        }
        if (deque_.empty()) return std::nullopt;
        T value = std::move(deque_.front());
        deque_.pop_front();
        not_full_.notify_one();
        return std::optional<T>(std::move(value));
    }

    // -------------------------------------------------------------------------
    // 状态
    // -------------------------------------------------------------------------

    /// @brief 优雅关闭：不再接受新元素，已入队的仍可取出。
    void close() {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
        not_empty_.notify_all();
        not_full_.notify_all();
    }

    /// @brief 是否已关闭。
    [[nodiscard]] bool is_closed() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return closed_;
    }

    /// @brief 当前队列大小。
    [[nodiscard]] std::size_t size() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return deque_.size();
    }

    /// @brief 队列容量。
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

    /// @brief 是否为空。
    [[nodiscard]] bool empty() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return deque_.empty();
    }

private:
    std::size_t capacity_;
    std::deque<T> deque_;
    mutable std::mutex mutex_;
    std::condition_variable not_empty_;
    std::condition_variable not_full_;
    bool closed_ = false;
};

}  // namespace concurrency
}  // namespace openocean
