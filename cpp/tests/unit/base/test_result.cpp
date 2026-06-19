#include "openocean/base/result.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <utility>

using namespace openocean;

namespace {

struct MoveOnlyInt {
    int value = 0;

    explicit MoveOnlyInt(int v) : value(v) {}

    MoveOnlyInt(MoveOnlyInt&&) noexcept = default;
    MoveOnlyInt& operator=(MoveOnlyInt&&) noexcept = default;
    MoveOnlyInt(const MoveOnlyInt&) = delete;
    MoveOnlyInt& operator=(const MoveOnlyInt&) = delete;
};

}  // namespace

TEST_CASE("Result Ok stores a value", "[result]") {
    auto r = Result<int>::Ok(42);
    REQUIRE(r.ok());
    REQUIRE_FALSE(r.is_error());
    REQUIRE(r.value() == 42);
}

TEST_CASE("Result supports string values", "[result]") {
    auto r = Result<std::string>::Ok(std::string("hello"));
    REQUIRE(r.value() == "hello");
}

TEST_CASE("Result supports move-only values", "[result]") {
    auto r = Result<MoveOnlyInt>::Ok(MoveOnlyInt(99));
    REQUIRE(r.ok());
    REQUIRE(r.value().value == 99);
}

TEST_CASE("Result Error stores status", "[result]") {
    auto r = Result<int>::Error(ErrorCode::kResourceExhausted, "out of memory");
    REQUIRE_FALSE(r.ok());
    REQUIRE(r.is_error());

    Status s = r.status();
    REQUIRE(s.code() == ErrorCode::kResourceExhausted);
    REQUIRE(s.message() == "out of memory");
}

TEST_CASE("Result Error preserves full status context", "[result]") {
    auto status = Status::Error(ErrorCode::kInvalidArgument,
                                "bad cache key",
                                "cache",
                                "node_a",
                                "pin_b",
                                "fingerprint.params",
                                "Use a stable non-empty key.");
    auto r = Result<int>::Error(std::move(status));
    REQUIRE(r.is_error());

    Status stored = r.status();
    REQUIRE(stored.code() == ErrorCode::kInvalidArgument);
    REQUIRE(stored.message() == "bad cache key");
    REQUIRE(stored.location() == "cache");
    REQUIRE(stored.node_id() == "node_a");
    REQUIRE(stored.pin_id() == "pin_b");
    REQUIRE(stored.field_path() == "fingerprint.params");
    REQUIRE(stored.suggestion() == "Use a stable non-empty key.");
}

TEST_CASE("Result Error rejects accidental OK status", "[result]") {
    auto r = Result<int>::Error(Status::Ok());
    REQUIRE(r.is_error());
    REQUIRE(r.status().code() == ErrorCode::kUnknown);
    REQUIRE(r.status().message() == "Result::Error received an OK status");
}

TEST_CASE("Result value_or returns the held value on success", "[result]") {
    auto r = Result<int>::Ok(10);
    REQUIRE(r.value_or(0) == 10);
}

TEST_CASE("Result value_or returns fallback on failure", "[result]") {
    auto r = Result<int>::Error(ErrorCode::kUnknown, "failed");
    REQUIRE(r.value_or(42) == 42);
}

TEST_CASE("Result value_or supports string fallback", "[result]") {
    auto r = Result<std::string>::Error(ErrorCode::kParseError, "bad json");
    REQUIRE(r.value_or("fallback") == "fallback");
}

TEST_CASE("Result can be move constructed", "[result][move]") {
    auto r1 = Result<int>::Ok(100);
    Result<int> r2 = std::move(r1);
    REQUIRE(r2.ok());
    REQUIRE(r2.value() == 100);
}

TEST_CASE("Result can be move assigned", "[result][move]") {
    auto r1 = Result<int>::Ok(7);
    auto r2 = Result<int>::Ok(3);
    r2 = std::move(r1);
    REQUIRE(r2.value() == 7);
}

TEST_CASE("Result rvalue value moves held string", "[result][move]") {
    auto r = Result<std::string>::Ok(std::string("movable"));
    std::string moved = std::move(r).value();
    REQUIRE(moved == "movable");
}

TEST_CASE("Result rvalue value_or moves held string", "[result][move]") {
    auto r = Result<std::string>::Ok(std::string("hello"));
    std::string result = std::move(r).value_or("fallback");
    REQUIRE(result == "hello");
}

TEST_CASE("Result handles large values", "[result][edge]") {
    std::string big(10000, 'x');
    auto r = Result<std::string>::Ok(big);
    REQUIRE(r.value().size() == 10000);
}

TEST_CASE("Result ok and error states stay distinct", "[result][edge]") {
    auto ok_r = Result<int>::Ok(1);
    auto err_r = Result<int>::Error(ErrorCode::kIoError, "disk full");
    REQUIRE(ok_r.ok());
    REQUIRE(err_r.is_error());
    REQUIRE(ok_r.value() == 1);
    REQUIRE(err_r.status().code() == ErrorCode::kIoError);
}
