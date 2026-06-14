#pragma once
/// @file buffer.hpp
/// @brief Buffer 和 BufferView — 内存池分配的大缓冲 RAII 包装。
///
/// Buffer 是 move-only 的大缓冲：由 MemoryPool 分配，析构时自动归还。
/// BufferView 是无所有权的视图（类似 std::span），用于零拷贝数据传递。

#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>

namespace openocean {
namespace memory {

// =============================================================================
// BufferView — 无所有权的连续内存视图
// =============================================================================

/// @brief 只读或可写的连续内存视图（类似 std::span）。
///
/// 不持有内存所有权，仅引用由 MemoryPool 或外部来源提供的缓冲。
struct BufferView {
    void*       data = nullptr;  ///< 起始地址
    std::size_t size_bytes = 0;  ///< 字节数

    /// @brief 作为 T 类型指针访问。
    template <typename T>
    [[nodiscard]] T* as() noexcept { return static_cast<T*>(data); }

    template <typename T>
    [[nodiscard]] const T* as() const noexcept { return static_cast<const T*>(data); }

    /// @brief 是否非空。
    [[nodiscard]] bool valid() const noexcept { return data != nullptr && size_bytes > 0; }
};

// =============================================================================
// Buffer — 有所有权的分配缓冲（move-only）
// =============================================================================

/// @brief 持有内存池分配的大缓冲。
///
/// 析构时自动调用 deleter 将内存归还给 MemoryPool。
/// 类似 PooledPtr，但面向大缓冲而非小对象。
class Buffer {
public:
    using Deleter = std::function<void(void*, std::size_t)>;

    /// @brief 默认构造（空缓冲）。
    Buffer() noexcept = default;

    /// @brief 构造 Buffer，携带裸指针、大小和归还回调。
    Buffer(void* data, std::size_t size_bytes, Deleter deleter)
        : data_(data)
        , size_bytes_(size_bytes)
        , deleter_(std::move(deleter)) {}

    ~Buffer() { reset(); }

    // 禁止拷贝，允许移动
    Buffer(Buffer&& other) noexcept
        : data_(other.data_)
        , size_bytes_(other.size_bytes_)
        , deleter_(std::move(other.deleter_))
    {
        other.data_ = nullptr;
        other.size_bytes_ = 0;
    }

    Buffer& operator=(Buffer&& other) noexcept {
        if (this != &other) {
            reset();
            data_ = other.data_;
            size_bytes_ = other.size_bytes_;
            deleter_ = std::move(other.deleter_);
            other.data_ = nullptr;
            other.size_bytes_ = 0;
        }
        return *this;
    }

    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;

    // -------------------------------------------------------------------------
    // 访问器
    // -------------------------------------------------------------------------

    /// @brief 裸指针。
    [[nodiscard]] void* data() noexcept { return data_; }
    [[nodiscard]] const void* data() const noexcept { return data_; }

    /// @brief 字节大小。
    [[nodiscard]] std::size_t size_bytes() const noexcept { return size_bytes_; }

    /// @brief 作为 T 类型指针访问。
    template <typename T>
    [[nodiscard]] T* as() noexcept { return static_cast<T*>(data_); }

    /// @brief 生成无所有权视图。
    [[nodiscard]] BufferView view() const noexcept {
        return BufferView{const_cast<void*>(data_), size_bytes_};
    }

    /// @brief 有效检查。
    [[nodiscard]] bool valid() const noexcept { return data_ != nullptr && size_bytes_ > 0; }
    [[nodiscard]] explicit operator bool() const noexcept { return valid(); }

    // -------------------------------------------------------------------------
    // 操作
    // -------------------------------------------------------------------------

    /// @brief 手动归还缓冲（重复调用安全）。
    void reset() noexcept {
        if (data_ && deleter_) {
            deleter_(data_, size_bytes_);
        }
        data_ = nullptr;
        size_bytes_ = 0;
        deleter_ = nullptr;
    }

    /// @brief 释放所有权，返回裸指针（调用方负责归还）。
    [[nodiscard]] void* release() noexcept {
        void* raw = data_;
        data_ = nullptr;
        size_bytes_ = 0;
        deleter_ = nullptr;
        return raw;
    }

private:
    void* data_ = nullptr;
    std::size_t size_bytes_ = 0;
    Deleter deleter_;
};

}  // namespace memory
}  // namespace openocean
