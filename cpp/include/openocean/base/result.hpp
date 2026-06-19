#pragma once

#include "status.hpp"

#include <cassert>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace openocean {

template <typename T>
class Result {
    static_assert(!std::is_reference_v<T>, "Result<T> cannot hold references");
    static_assert(!std::is_same_v<T, void>, "Use Status instead of Result<void>");

public:
    [[nodiscard]] static Result Ok(T value) noexcept(std::is_nothrow_move_constructible_v<T>) {
        return Result(std::move(value));
    }

    [[nodiscard]] static Result Error(ErrorCode code, std::string message) noexcept {
        return Result(Status::Error(code, std::move(message)));
    }

    [[nodiscard]] static Result Error(Status status) noexcept {
        if (status.ok()) {
            status = Status::Error(ErrorCode::kUnknown,
                                   "Result::Error received an OK status");
        }
        return Result(std::move(status));
    }

    [[nodiscard]] bool ok() const noexcept { return std::holds_alternative<T>(data_); }
    [[nodiscard]] bool is_error() const noexcept { return !ok(); }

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

    [[nodiscard]] Status status() const noexcept {
        assert(is_error() && "Result::status() called on ok state");
        return std::get<Status>(data_);
    }

    template <typename U>
    [[nodiscard]] T value_or(U&& default_value) const&
        noexcept(std::is_nothrow_copy_constructible_v<T>)
    {
        static_assert(std::is_convertible_v<U&&, T>, "default_value must convert to T");
        if (ok()) return value();
        return static_cast<T>(std::forward<U>(default_value));
    }

    template <typename U>
    [[nodiscard]] T value_or(U&& default_value) &&
        noexcept(std::is_nothrow_move_constructible_v<T>)
    {
        static_assert(std::is_convertible_v<U&&, T>, "default_value must convert to T");
        if (ok()) return std::move(value());
        return static_cast<T>(std::forward<U>(default_value));
    }

    Result(Result&&) noexcept(std::is_nothrow_move_constructible_v<T>) = default;
    Result& operator=(Result&&) noexcept(std::is_nothrow_move_assignable_v<T>) = default;

    Result(const Result&) = delete;
    Result& operator=(const Result&) = delete;

    ~Result() = default;

private:
    explicit Result(T value) noexcept(std::is_nothrow_move_constructible_v<T>)
        : data_(std::move(value)) {}

    explicit Result(Status status) noexcept
        : data_(std::move(status)) {}

    std::variant<T, Status> data_;
};

}  // namespace openocean
