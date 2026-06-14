/// @file test_status.cpp
/// @brief Status 和 ErrorCode 的单元测试。
///
/// 测试覆盖：
///   - 成功路径构造
///   - 失败路径构造
///   - 错误码 ↔ 字符串映射
///   - 相等比较
///   - Error 与 Status 互转

#include "openocean/base/status.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace openocean;

// =============================================================================
// ErrorCode — 字符串映射
// =============================================================================

TEST_CASE("ErrorCode: kOk 映射为 \"Ok\"", "[status][error_code]") {
    REQUIRE(to_string(ErrorCode::kOk) == "Ok");
}

TEST_CASE("ErrorCode: 所有已定义错误码都有非空字符串", "[status][error_code]") {
    // 抽样检查每个范围的代表性错误码
    auto check = [](ErrorCode code) {
        auto s = to_string(code);
        REQUIRE_FALSE(s.empty());
        // 不应返回防御性的 UnknownErrorCode
        REQUIRE(s != "UnknownErrorCode");
    };

    check(ErrorCode::kUnknown);
    check(ErrorCode::kInternal);
    check(ErrorCode::kParseError);
    check(ErrorCode::kJsonSyntax);
    check(ErrorCode::kSchemaViolation);
    check(ErrorCode::kCycleDetected);
    check(ErrorCode::kRuntimeError);
    check(ErrorCode::kIoError);
    check(ErrorCode::kPluginError);
    check(ErrorCode::kCacheError);
}

TEST_CASE("ErrorCode: to_uint32 与枚举值一致", "[status][error_code]") {
    REQUIRE(to_uint32(ErrorCode::kOk) == 0);
    REQUIRE(to_uint32(ErrorCode::kUnknown) == 1000);
    REQUIRE(to_uint32(ErrorCode::kCacheCorrupt) == 1701);
}

// =============================================================================
// Status — 成功路径
// =============================================================================

TEST_CASE("Status: Ok() 表示成功", "[status]") {
    Status s = Status::Ok();
    REQUIRE(s.ok());
    REQUIRE_FALSE(s.is_error());
    REQUIRE(s.code() == ErrorCode::kOk);
    REQUIRE(s.message().empty());
}

// =============================================================================
// Status — 失败路径
// =============================================================================

TEST_CASE("Status: Error() 表示失败", "[status]") {
    Status s = Status::Error(ErrorCode::kInvalidArgument, "x must be > 0");
    REQUIRE_FALSE(s.ok());
    REQUIRE(s.is_error());
    REQUIRE(s.code() == ErrorCode::kInvalidArgument);
    REQUIRE(s.message() == "x must be > 0");
}

TEST_CASE("Status: Error() 携带位置信息", "[status]") {
    Status s = Status::Error(ErrorCode::kInternal, "oops", "compiler.cpp:42");
    REQUIRE_FALSE(s.ok());
    REQUIRE(s.location() == "compiler.cpp:42");
    REQUIRE(s.message() == "oops");
}

// =============================================================================
// Status — 相等比较
// =============================================================================

TEST_CASE("Status: 相同错误码和消息的 Status 相等", "[status]") {
    Status a = Status::Error(ErrorCode::kTimeout, "连接超时");
    Status b = Status::Error(ErrorCode::kTimeout, "连接超时");
    REQUIRE(a == b);
}

TEST_CASE("Status: 不同错误码的 Status 不相等", "[status]") {
    Status a = Status::Error(ErrorCode::kTimeout, "timeout");
    Status b = Status::Error(ErrorCode::kCancelled, "timeout");
    REQUIRE(a != b);
}

TEST_CASE("Status: 成功与失败不相等", "[status]") {
    Status ok = Status::Ok();
    Status err = Status::Error(ErrorCode::kUnknown, "?");
    REQUIRE(ok != err);
}

// =============================================================================
// Error — 与 Status 互转
// =============================================================================

TEST_CASE("Error: from_status 保留错误码和消息", "[status][error]") {
    Status s = Status::Error(ErrorCode::kFileNotFound, "data.nc not found");
    Error e = Error::from_status(s);

    REQUIRE(e.code == ErrorCode::kFileNotFound);
    REQUIRE(e.message == "data.nc not found");
    // 未设置的字段应为默认值
    REQUIRE(e.module.empty());
    REQUIRE(e.node_id.empty());
}

TEST_CASE("Error: to_status 往返转换", "[status][error]") {
    Status original = Status::Error(ErrorCode::kPluginError, "failed to load");
    Error   e        = Error::from_status(original);
    Status  round    = e.to_status();

    REQUIRE(round.code() == original.code());
    REQUIRE(round.message() == original.message());
}

TEST_CASE("Error: 可携带 NodeId 和 field_path", "[status][error]") {
    Error e;
    e.code       = ErrorCode::kPinTypeMismatch;
    e.message    = "Pin type mismatch";
    e.module     = "compiler";
    e.node_id    = "node-bellhop";
    e.pin_id     = "input-ssp";
    e.field_path = "environment.sound_speed_profile";
    e.suggestion = "Insert PressureFieldToTransferFunction node";

    REQUIRE(e.code == ErrorCode::kPinTypeMismatch);
    REQUIRE(e.node_id == "node-bellhop");
    REQUIRE(e.field_path == "environment.sound_speed_profile");
    REQUIRE(e.suggestion.find("TransferFunction") != std::string::npos);
}
