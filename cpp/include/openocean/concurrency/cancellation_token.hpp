#pragma once
/// @file cancellation_token.hpp
/// @brief CancellationToken — 协作式取消机制。
///
/// 用于在 DAG Runtime 中传播取消信号：
///   - 用户取消运行
///   - 上游任务失败导致下游取消
///   - 超时取消
///
/// 取消是协作式的：被取消方必须主动检查 is_cancelled()。
/// CancellationToken 不可重置（一次性信号）。

#include <atomic>
#include <memory>

namespace openocean {
namespace concurrency {

// =============================================================================
// CancellationToken — 不可重置的取消信号
// =============================================================================

/// @brief 线程安全的取消令牌。
///
/// 使用方式：
///   1. 创建者持有 CancellationTokenSource。
///   2. 被调用方持有 CancellationToken（通过 source.token() 获取）。
///   3. 创建者调用 source.cancel()。
///   4. 被调用方轮询 token.is_cancelled() 或注册回调。
///
/// 取消后不可撤销。
class CancellationToken {
public:
    /// @brief 构造一个未取消的令牌。
    CancellationToken() : cancelled_(std::make_shared<std::atomic<bool>>(false)) {}

    /// @brief 是否已被取消。
    [[nodiscard]] bool is_cancelled() const noexcept {
        return cancelled_->load(std::memory_order_acquire);
    }

    /// @brief 隐式布尔转换：等价于 is_cancelled()。
    [[nodiscard]] explicit operator bool() const noexcept {
        return is_cancelled();
    }

private:
    friend class CancellationTokenSource;

    explicit CancellationToken(std::shared_ptr<std::atomic<bool>> state) noexcept
        : cancelled_(std::move(state)) {}

    std::shared_ptr<std::atomic<bool>> cancelled_;
};

// =============================================================================
// CancellationTokenSource — 取消信号的发送端
// =============================================================================

/// @brief 持有取消信号的写入端。
///
/// 只能移动，不能拷贝（保证唯一写入者）。
class CancellationTokenSource {
public:
    CancellationTokenSource() : cancelled_(std::make_shared<std::atomic<bool>>(false)) {}

    /// @brief 发射取消信号。
    /// 幂等：多次调用安全，第二次无效果。
    void cancel() noexcept {
        cancelled_->store(true, std::memory_order_release);
    }

    /// @brief 获取关联的只读令牌。
    [[nodiscard]] CancellationToken token() const noexcept {
        return CancellationToken(cancelled_);
    }

    /// @brief 是否已发射取消信号。
    [[nodiscard]] bool is_cancelled() const noexcept {
        return cancelled_->load(std::memory_order_acquire);
    }

    // 禁止拷贝，允许移动
    CancellationTokenSource(const CancellationTokenSource&) = delete;
    CancellationTokenSource& operator=(const CancellationTokenSource&) = delete;
    CancellationTokenSource(CancellationTokenSource&&) noexcept = default;
    CancellationTokenSource& operator=(CancellationTokenSource&&) noexcept = default;

private:
    std::shared_ptr<std::atomic<bool>> cancelled_;
};

}  // namespace concurrency
}  // namespace openocean
