#pragma once
/// @file task_queue.hpp
/// @brief TaskQueue — 独立的线程安全优先级任务队列。
///
/// 与 ThreadPool 解耦：ThreadPool 持有 TaskQueue 而不是内嵌。
/// 支持多个生产者（submit）和一个消费者（ThreadPool worker loop）。

#include "thread_pool_options.hpp"

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <queue>
#include <optional>

namespace openocean {
namespace concurrency {

/// @brief 线程安全的优先级任务队列（MPSC 优化）。
///
/// 使用 std::priority_queue + mutex + condition_variable。
/// 支持：
///   - 优先级排序
///   - 阻塞弹出（带超时）
///   - 非阻塞尝试弹出
///   - 优雅关闭
class TaskQueue {
public:
    using TaskFunction = std::function<void()>;

    /// @brief 任务条目（优先级 + 函数）。
    struct Entry {
        TaskPriority priority = TaskPriority::kNormal;
        TaskFunction function;

        [[nodiscard]] bool operator<(const Entry& rhs) const noexcept {
            return static_cast<int>(priority) < static_cast<int>(rhs.priority);
        }
    };

    /// @brief 构造。
    /// @param max_size 最大队列长度（0 = 无限制）。
    explicit TaskQueue(std::size_t max_size = 0) noexcept
        : max_size_(max_size) {}

    // -------------------------------------------------------------------------
    // 入队
    // -------------------------------------------------------------------------

    /// @brief 阻塞入队（直到有空位或队列关闭）。
    /// @return true 入队成功，false 已关闭。
    [[nodiscard]] bool push(Entry entry) {
        std::unique_lock<std::mutex> lock(mutex_);
        not_full_.wait(lock, [this] {
            return !is_full_unsafe() || closed_;
        });
        if (closed_) return false;
        queue_.push(std::move(entry));
        not_empty_.notify_one();
        ++size_;
        return true;
    }

    /// @brief 尝试入队（非阻塞）。
    [[nodiscard]] bool try_push(Entry entry) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (closed_ || is_full_unsafe()) return false;
        queue_.push(std::move(entry));
        not_empty_.notify_one();
        ++size_;
        return true;
    }

    // -------------------------------------------------------------------------
    // 出队
    // -------------------------------------------------------------------------

    /// @brief 阻塞出队（直到有任务或队列关闭）。
    /// @return 任务条目，如果关闭且为空则 std::nullopt。
    [[nodiscard]] std::optional<Entry> pop() {
        std::unique_lock<std::mutex> lock(mutex_);
        not_empty_.wait(lock, [this] {
            return !queue_.empty() || closed_;
        });
        if (queue_.empty()) return std::nullopt;
        Entry entry = queue_.top();
        queue_.pop();
        --size_;
        not_full_.notify_one();
        return std::optional<Entry>(std::move(entry));
    }

    /// @brief 尝试出队（非阻塞）。
    [[nodiscard]] std::optional<Entry> try_pop() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.empty()) return std::nullopt;
        Entry entry = queue_.top();
        queue_.pop();
        --size_;
        not_full_.notify_one();
        return std::optional<Entry>(std::move(entry));
    }

    // -------------------------------------------------------------------------
    // 状态
    // -------------------------------------------------------------------------

    /// @brief 关闭队列：不接受新任务，已入队的仍可取出。
    void close() {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
        not_empty_.notify_all();
        not_full_.notify_all();
    }

    [[nodiscard]] bool is_closed() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return closed_;
    }

    [[nodiscard]] std::size_t size() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return size_;
    }

    [[nodiscard]] bool empty() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return queue_.empty();
    }

private:
    [[nodiscard]] bool is_full_unsafe() const noexcept {
        return max_size_ > 0 && size_ >= max_size_;
    }

    std::size_t max_size_;
    std::priority_queue<Entry> queue_;
    std::size_t size_ = 0;
    mutable std::mutex mutex_;
    std::condition_variable not_empty_;
    std::condition_variable not_full_;
    bool closed_ = false;
};

}  // namespace concurrency
}  // namespace openocean
