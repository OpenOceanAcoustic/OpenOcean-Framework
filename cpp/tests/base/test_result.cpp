/// @file test_result.cpp
/// @brief Result<T> 的单元测试。
///
/// 测试覆盖：
///   - 成功路径（Ok 构造、value 访问）
///   - 失败路径（Error 构造、status 访问）
///   - Move-only 语义
///   - value_or() 回退
///   - 边界情况（大对象、自定义类型）

#include "openocean/base/result.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <utility>  // std::move

using namespace openocean;

// =============================================================================
// 辅助：自定义 move-only 类型
// =============================================================================

namespace {

/// @brief 用于测试 Result 与 move-only 类型兼容性的简单包装。
struct MoveOnlyInt {
    int value = 0;

    explicit MoveOnlyInt(int v) : value(v) {}

    // move-only
    MoveOnlyInt(MoveOnlyInt&&) noexcept = default;
    MoveOnlyInt& operator=(MoveOnlyInt&&) noexcept = default;
    MoveOnlyInt(const MoveOnlyInt&) = delete;
    MoveOnlyInt& operator=(const MoveOnlyInt&) = delete;
};

}  // namespace

// =============================================================================
// 成功路径
// =============================================================================

TEST_CASE("Result: Ok() 表示成功", "[result]") {
    auto r = Result<int>::Ok(42);
    REQUIRE(r.ok());
    REQUIRE_FALSE(r.is_error());
}

TEST_CASE("Result: value() 返回持有的值", "[result]") {
    auto r = Result<int>::Ok(42);
    REQUIRE(r.value() == 42);
}

TEST_CASE("Result: 支持 std::string 类型", "[result]") {
    auto r = Result<std::string>::Ok(std::string("hello"));
    REQUIRE(r.value() == "hello");
}

TEST_CASE("Result: 支持 move-only 类型", "[result]") {
    auto r = Result<MoveOnlyInt>::Ok(MoveOnlyInt(99));
    REQUIRE(r.ok());
    REQUIRE(r.value().value == 99);
}

// =============================================================================
// 失败路径
// =============================================================================

TEST_CASE("Result: Error() 表示失败", "[result]") {
    auto r = Result<int>::Error(ErrorCode::kInvalidArgument, "division by zero");
    REQUIRE_FALSE(r.ok());
    REQUIRE(r.is_error());
}

TEST_CASE("Result: status() 返回错误信息", "[result]") {
    auto r = Result<int>::Error(ErrorCode::kResourceExhausted, "out of memory");
    Status s = r.status();
    REQUIRE(s.code() == ErrorCode::kResourceExhausted);
    REQUIRE(s.message() == "out of memory");
}

// =============================================================================
// value_or()
// =============================================================================

TEST_CASE("Result: value_or() 成功时返回持有的值", "[result]") {
    auto r = Result<int>::Ok(10);
    REQUIRE(r.value_or(0) == 10);
}

TEST_CASE("Result: value_or() 失败时返回默认值", "[result]") {
    auto r = Result<int>::Error(ErrorCode::kUnknown, "failed");
    REQUIRE(r.value_or(42) == 42);
}

TEST_CASE("Result: value_or() 支持字符串回退", "[result]") {
    auto r = Result<std::string>::Error(ErrorCode::kParseError, "bad json");
    REQUIRE(r.value_or("fallback") == "fallback");
}

// =============================================================================
// Move 语义
// =============================================================================

TEST_CASE("Result: 移动构造后源对象析构安全", "[result][move]") {
    auto r1 = Result<int>::Ok(100);
    Result<int> r2 = std::move(r1);  // move 构造
    REQUIRE(r2.ok());
    REQUIRE(r2.value() == 100);
    // r1 不再使用，但析构应安全
}

TEST_CASE("Result: 移动赋值后目标持有值", "[result][move]") {
    auto r1 = Result<int>::Ok(7);
    auto r2 = Result<int>::Ok(3);
    r2 = std::move(r1);
    REQUIRE(r2.value() == 7);
}

TEST_CASE("Result: 右值 value() 可用于移动语义", "[result][move]") {
    auto r = Result<std::string>::Ok(std::string("movable"));
    std::string moved = std::move(r).value();  // 右值引用版本的 value()
    REQUIRE(moved == "movable");
}

TEST_CASE("Result: 右值 value_or() 移动值", "[result][move]") {
    auto r = Result<std::string>::Ok(std::string("hello"));
    std::string result = std::move(r).value_or("fallback");
    REQUIRE(result == "hello");
}

// =============================================================================
// 边界情况
// =============================================================================

TEST_CASE("Result: 大对象（std::string 长字符串）", "[result][edge]") {
    std::string big(10000, 'x');
    auto r = Result<std::string>::Ok(big);
    REQUIRE(r.value().size() == 10000);
}

TEST_CASE("Result: Ok 和 Error 的 Status 不互相污染", "[result][edge]") {
    auto ok_r  = Result<int>::Ok(1);
    auto err_r = Result<int>::Error(ErrorCode::kIoError, "disk full");
    REQUIRE(ok_r.ok());
    REQUIRE(err_r.is_error());
    REQUIRE(ok_r.value() == 1);
    REQUIRE(err_r.status().code() == ErrorCode::kIoError);
}
