#pragma once
/// @file future.hpp
/// @brief Future<T> + Promise<T> — 轻量异步值传递通道。

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace openocean {
namespace concurrency {

// =============================================================================
// 前向声明 + 共享 State
// =============================================================================

template <typename T>
class Future;
template <typename T>
class Promise;

namespace detail {
template <typename T>
struct FutureState {
    std::optional<T> value;
    std::exception_ptr exception;
    std::atomic<bool> ready{false};
    bool has_value = false;
    std::mutex mutex;
    std::condition_variable cv;
};
}  // namespace detail

// =============================================================================
// Promise<T>
// =============================================================================

template <typename T>
class Promise {
    static_assert(!std::is_reference_v<T>, "Promise 不能持有引用");

public:
    Promise() : state_(std::make_shared<detail::FutureState<T>>()) {}
    ~Promise() {
        if (state_ && !state_->ready.load(std::memory_order_acquire)) {
            try {
                throw std::runtime_error("broken promise");
            } catch (...) {
                set_exception(std::current_exception());
            }
        }
    }

    Promise(Promise&&) noexcept = default;
    Promise& operator=(Promise&&) noexcept = default;
    Promise(const Promise&) = delete;
    Promise& operator=(const Promise&) = delete;

    void set_value(T value) {
        auto& s = *state_;
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.ready.load(std::memory_order_acquire)) return;
        s.value = std::move(value);
        s.has_value = true;
        s.ready.store(true, std::memory_order_release);
        s.cv.notify_all();
    }

    void set_exception(std::exception_ptr ex) {
        auto& s = *state_;
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.ready.load(std::memory_order_acquire)) return;
        s.exception = std::move(ex);
        s.has_value = false;
        s.ready.store(true, std::memory_order_release);
        s.cv.notify_all();
    }

    [[nodiscard]] Future<T> get_future() noexcept;

private:
    friend class Future<T>;
    std::shared_ptr<detail::FutureState<T>> state_;
};

// =============================================================================
// Future<T>
// =============================================================================

template <typename T>
class Future {
public:
    Future() = default;
    Future(Future&&) noexcept = default;
    Future& operator=(Future&&) noexcept = default;
    Future(const Future&) = delete;
    Future& operator=(const Future&) = delete;

    [[nodiscard]] T get() {
        wait();
        return extract_value();
    }

    template <typename Rep, typename Period>
    [[nodiscard]] std::optional<T> get_for(const std::chrono::duration<Rep, Period>& timeout) {
        if (!wait_for(timeout)) return std::nullopt;
        return extract_value();
    }

    void wait() const {
        if (!state_) throw std::runtime_error("Future: no state");
        if (state_->ready.load(std::memory_order_acquire)) return;
        std::unique_lock<std::mutex> lock(state_->mutex);
        state_->cv.wait(lock, [this] { return state_->ready.load(std::memory_order_acquire); });
    }

    template <typename Rep, typename Period>
    [[nodiscard]] bool wait_for(const std::chrono::duration<Rep, Period>& timeout) const {
        if (!state_) return false;
        if (state_->ready.load(std::memory_order_acquire)) return true;
        std::unique_lock<std::mutex> lock(state_->mutex);
        return state_->cv.wait_for(
            lock, timeout, [this] { return state_->ready.load(std::memory_order_acquire); });
    }

    [[nodiscard]] bool is_ready() const noexcept {
        return state_ && state_->ready.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool valid() const noexcept { return state_ != nullptr; }

private:
    friend class Promise<T>;
    explicit Future(std::shared_ptr<detail::FutureState<T>> s) noexcept : state_(std::move(s)) {}

    T extract_value() {
        auto& s = *state_;
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.exception) std::rethrow_exception(s.exception);
        if (!s.has_value) throw std::runtime_error("Future: no value");
        return std::move(*s.value);
    }

    std::shared_ptr<detail::FutureState<T>> state_;
};

// =============================================================================
// Promise<T>::get_future() — 必须在 Future<T> 定义后实现
// =============================================================================

template <typename T>
inline Future<T> Promise<T>::get_future() noexcept {
    return Future<T>(state_);
}

}  // namespace concurrency
}  // namespace openocean
