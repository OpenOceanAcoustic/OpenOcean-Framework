#pragma once
/// @file scope_guard.hpp
/// @brief ScopeGuard — RAII 作用域清理工具。
///
/// 类似 std::experimental::scope_exit / folly::ScopeGuard。
/// 构造时接受一个可调用对象，析构时自动执行。
///
/// 特性：
///   - dismiss() 取消执行（用于成功路径）
///   - 移动语义支持
///   - noexcept 析构（吞掉异常）
///
/// 使用示例：
/// @code
///   void* buf = malloc(1024);
///   ScopeGuard guard([buf] { free(buf); });  // 保证 buf 被释放
///   // ... 可能抛异常的操作 ...
///   guard.dismiss();  // 成功：手动释放后取消 guard
/// @endcode

#include <type_traits>
#include <utility>

namespace openocean {
namespace resource {

template <typename F>
class ScopeGuard {
    static_assert(std::is_nothrow_invocable_v<F>,
                  "ScopeGuard 的回调必须标记为 noexcept");

public:
    /// @brief 构造 ScopeGuard。
    /// @param fn 析构时执行的回调（必须 noexcept）。
    explicit ScopeGuard(F&& fn) noexcept
        : fn_(std::forward<F>(fn))
        , active_(true) {}

    /// @brief 析构：如果未 dismiss() 则执行回调。
    ~ScopeGuard() noexcept {
        if (active_) {
            fn_();
        }
    }

    // 禁止拷贝
    ScopeGuard(const ScopeGuard&) = delete;
    ScopeGuard& operator=(const ScopeGuard&) = delete;

    /// @brief 移动构造：接管源的回调，源被 dismiss。
    ScopeGuard(ScopeGuard&& other) noexcept
        : fn_(std::move(other.fn_))
        , active_(other.active_)
    {
        other.active_ = false;
    }

    /// @brief 移动赋值。
    ScopeGuard& operator=(ScopeGuard&& other) noexcept {
        if (this != &other) {
            if (active_) fn_();  // 先执行当前回调
            fn_ = std::move(other.fn_);
            active_ = other.active_;
            other.active_ = false;
        }
        return *this;
    }

    /// @brief 取消回调执行（通常在成功路径调用）。
    void dismiss() noexcept { active_ = false; }

    /// @brief 是否处于活跃状态。
    [[nodiscard]] bool active() const noexcept { return active_; }

private:
    F fn_;
    bool active_;
};

/// @brief CTAD 推导指引（C++17）。
template <typename F>
ScopeGuard(F) -> ScopeGuard<F>;

/// @brief 便捷工厂函数。
template <typename F>
[[nodiscard]] auto make_scope_guard(F&& fn) noexcept {
    return ScopeGuard<std::decay_t<F>>(std::forward<F>(fn));
}

}  // namespace resource
}  // namespace openocean
