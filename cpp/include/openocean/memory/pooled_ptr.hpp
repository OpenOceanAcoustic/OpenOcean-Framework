#pragma once
/// @file pooled_ptr.hpp
/// @brief PooledPtr<T> — 自动归还对象池的 RAII 智能指针。
///
/// 类似 std::unique_ptr<T>，但析构时调用自定义 deleter（归还到池）而非 delete。
/// PooledPtr 是 move-only 类型，禁止拷贝，保证池对象所有权唯一。

#include <cstddef>
#include <functional>
#include <utility>

namespace openocean {
namespace memory {

// =============================================================================
// PooledPtr<T> — 对象池 RAII 指针
// =============================================================================

/// @brief 持有对象池中借出对象的独占所有权。
///
/// 析构时自动调用预注册的 deleter（通常是 ObjectPool::release()），
/// 将对象归还到池中。行为和 std::unique_ptr 完全一致。
///
/// @tparam T 池管理的对象类型。
///
/// 使用示例：
/// @code
///   {
///     auto ptr = pool.acquire(1, 2, 3);
///     ptr->do_work();
///   }  // ptr 离开作用域，自动归还
/// @endcode
template <typename T>
class PooledPtr {
public:
    /// @brief 删除器类型：void(T*)。
    using Deleter = std::function<void(T*)>;

    // -------------------------------------------------------------------------
    // 构造与析构
    // -------------------------------------------------------------------------

    /// @brief 默认构造（空指针）。
    PooledPtr() noexcept = default;

    /// @brief 构造持有 raw 指针和归还回调的 PooledPtr。
    /// @param ptr 裸指针（通常由 ObjectPool::acquire() 返回）。
    /// @param deleter 析构时调用的归还回调。
    PooledPtr(T* ptr, Deleter deleter)
        : ptr_(ptr), deleter_(std::move(deleter)) {}

    /// @brief 析构时自动归还对象。
    ~PooledPtr() {
        reset();
    }

    // -------------------------------------------------------------------------
    // Move-only 语义
    // -------------------------------------------------------------------------

    /// @brief 移动构造：接管所有权，源指针置空。
    PooledPtr(PooledPtr&& other) noexcept
        : ptr_(other.ptr_)
        , deleter_(std::move(other.deleter_))
    {
        other.ptr_ = nullptr;
    }

    /// @brief 移动赋值：先归还当前对象，再接管源对象。
    PooledPtr& operator=(PooledPtr&& other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            deleter_ = std::move(other.deleter_);
            other.ptr_ = nullptr;
        }
        return *this;
    }

    // 禁止拷贝
    PooledPtr(const PooledPtr&) = delete;
    PooledPtr& operator=(const PooledPtr&) = delete;

    // -------------------------------------------------------------------------
    // 访问器
    // -------------------------------------------------------------------------

    /// @brief 获取裸指针（不转移所有权）。
    [[nodiscard]] T* get() const noexcept { return ptr_; }

    /// @brief 解引用运算符。
    [[nodiscard]] T& operator*() const noexcept { return *ptr_; }

    /// @brief 成员访问运算符。
    [[nodiscard]] T* operator->() const noexcept { return ptr_; }

    /// @brief 布尔检查：是否持有有效对象。
    [[nodiscard]] explicit operator bool() const noexcept { return ptr_ != nullptr; }

    // -------------------------------------------------------------------------
    // 操作
    // -------------------------------------------------------------------------

    /// @brief 手动归还对象（如果持有），指针置空。
    /// 重复调用安全（第二次调用无效果）。
    void reset() noexcept {
        if (ptr_ && deleter_) {
            deleter_(ptr_);
        }
        ptr_ = nullptr;
        deleter_ = nullptr;
    }

    /// @brief 释放所有权，返回裸指针且不触发 deleter。
    /// 调用方负责后续归还或删除。
    [[nodiscard]] T* release() noexcept {
        T* raw = ptr_;
        ptr_ = nullptr;
        deleter_ = nullptr;
        return raw;
    }

private:
    T* ptr_ = nullptr;
    Deleter deleter_;
};

}  // namespace memory
}  // namespace openocean
