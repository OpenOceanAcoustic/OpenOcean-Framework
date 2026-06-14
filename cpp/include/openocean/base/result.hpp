#pragma once
/// @file result.hpp
/// @brief Result<T> — move-only 的值或错误容器。
///
/// 设计原则（来自基础设施设计评审 §4.2）：
///   - 优先使用 Result<T> 返回可恢复错误，避免在高频路径依赖异常。
///   - 插件边界、C ABI、外部 EXE 调用必须使用显式错误码和错误消息。
///   - Result<T> 是 move-only 类型，禁止拷贝，避免大数组意外复制。
///
/// 工业级参考：
///   - Google Abseil StatusOr<T>
///   - Rust std::result::Result<T, E>
///   - LLVM Expected<T>

#include "status.hpp"

#include <cassert>
#include <type_traits>
#include <utility>
#include <variant>

namespace openocean {

namespace detail {
    /// @brief 哨兵类型，用于 variant 的占位（实际不使用 std::monostate 以保持语义清晰）。
    struct Empty {};
}  // namespace detail

// =============================================================================
// Result<T> — 持有 T 类型的值或 Status 错误
// =============================================================================

/// @brief move-only 的结果类型：成功时持有 T，失败时持有 Status。
///
/// @tparam T 成功时的值类型。必须满足：
///   - 非引用类型（T 不能是 T& 或 T&&）
///   - 非 void（void 场景请直接使用 Status）
///   - 需要支持移动构造（大多数 C++ 类型默认满足）
///
/// 使用示例：
/// @code
///   Result<int> divide(int a, int b) {
///     if (b == 0) return Result<int>::Error(ErrorCode::kInvalidArgument, "division by zero");
///     return Result<int>::Ok(a / b);
///   }
///
///   auto r = divide(10, 2);
///   if (r.ok()) {
///     std::cout << r.value() << '\n';   // 5
///   } else {
///     std::cerr << r.status().message() << '\n';
///   }
/// @endcode
template <typename T>
class Result {
    // --- 编译期约束 ---
    static_assert(!std::is_reference_v<T>,
                  "Result<T> 不能持有引用类型，请使用指针或 std::reference_wrapper");
    static_assert(!std::is_same_v<T, void>,
                  "Result<void> 不受支持，请直接使用 Status");

public:
    // --- 工厂方法 ---

    /// @brief 创建一个携带值的成功结果。
    /// @param value 要持有的值（会被移动进 Result）。
    /// @return ok() 为 true 的 Result。
    [[nodiscard]] static Result Ok(T value) noexcept(std::is_nothrow_move_constructible_v<T>) {
        return Result(std::move(value));
    }

    /// @brief 创建一个携带错误信息的结果。
    /// @param code 错误码。
    /// @param message 人类可读的错误描述。
    /// @return is_error() 为 true 的 Result。
    [[nodiscard]] static Result Error(ErrorCode code, std::string message) noexcept {
        return Result(Status::Error(code, std::move(message)));
    }

    // --- 状态查询 ---

    /// @brief 是否表示成功（持有值）。
    [[nodiscard]] bool ok() const noexcept { return std::holds_alternative<T>(data_); }

    /// @brief 是否表示失败（持有错误）。
    [[nodiscard]] bool is_error() const noexcept { return !ok(); }

    /// @brief 访问持有的值。
    /// @pre ok() == true。如果 is_error() 则行为未定义（Debug 模式下 assert 触发）。
    [[nodiscard]] T& value() & noexcept {
        assert(ok() && "Result::value() called on error state");
        return std::get<T>(data_);
    }
    [[nodiscard]] const T& value() const& noexcept {
        assert(ok() && "Result::value() called on error state");
        return std::get<T>(data_);
    }
    [[nodiscard]] T&& value() && noexcept {
        assert(ok() && "Result::value() called on error state");
        return std::get<T>(std::move(data_));
    }

    /// @brief 访问持有的错误信息。
    /// @pre is_error() == true。如果 ok() 则行为未定义（Debug 模式下 assert 触发）。
    [[nodiscard]] Status status() const noexcept {
        assert(is_error() && "Result::status() called on ok state");
        return std::get<Status>(data_);
    }

    /// @brief 如果 ok() 则返回持有的值，否则返回提供的默认值。
    /// @param default_value 失败时的回退值。
    /// @tparam U 默认值类型，必须能隐式转换为 T。
    template <typename U>
    [[nodiscard]] T value_or(U&& default_value) const&
        noexcept(std::is_nothrow_copy_constructible_v<T>)
    {
        static_assert(std::is_convertible_v<U&&, T>,
                      "default_value 必须能隐式转换为 T");
        if (ok()) return value();
        return static_cast<T>(std::forward<U>(default_value));
    }

    /// @brief 右值引用的 value_or：如果 ok() 则移动值，否则返回提供的默认值。
    template <typename U>
    [[nodiscard]] T value_or(U&& default_value) &&
        noexcept(std::is_nothrow_move_constructible_v<T>)
    {
        static_assert(std::is_convertible_v<U&&, T>,
                      "default_value 必须能隐式转换为 T");
        if (ok()) return std::move(value());
        return static_cast<T>(std::forward<U>(default_value));
    }

    // --- 生命周期（move-only） ---

    Result(Result&&) noexcept(std::is_nothrow_move_constructible_v<T>) = default;
    Result& operator=(Result&&) noexcept(std::is_nothrow_move_assignable_v<T>) = default;

    // 禁止拷贝，避免大数组被意外复制。
    Result(const Result&) = delete;
    Result& operator=(const Result&) = delete;

    ~Result() = default;

private:
    /// @brief 私有构造函数：成功路径。
    explicit Result(T value) noexcept(std::is_nothrow_move_constructible_v<T>)
        : data_(std::move(value)) {}

    /// @brief 私有构造函数：错误路径。
    explicit Result(Status status) noexcept
        : data_(std::move(status)) {}

    /// @brief 存储层：T（成功）或 Status（失败）。
    std::variant<T, Status> data_;
};

}  // namespace openocean
