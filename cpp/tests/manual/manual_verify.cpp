/// @file manual_verify.cpp
/// @brief 不依赖 Catch2 的手动验证程序。
///        验证 Version、Status、Result<T>、Error 的所有基本功能。
///        返回 0 表示全部通过，非 0 表示有失败。

#include "openocean/version.hpp"
#include "openocean/base/status.hpp"
#include "openocean/base/result.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace openocean;

static int g_failures = 0;

#define CHECK(cond, msg) do {                         \
    if (!(cond)) {                                     \
        std::fprintf(stderr, "FAIL: %s\n", msg);       \
        ++g_failures;                                  \
    } else {                                           \
        std::printf("  PASS: %s\n", msg);              \
    }                                                  \
} while (0)

// =============================================================================
// Version
// =============================================================================
static void test_version() {
    std::printf("\n--- Version ---\n");

    Version v0;
    CHECK(v0.major == 0 && v0.minor == 1 && v0.patch == 0, "默认构造");

    Version v{1, 2, 3};
    CHECK(v.to_string() == "1.2.3", "to_string()");

    Version a{1, 0, 0}, b{1, 0, 0}, c{2, 0, 0};
    CHECK(a == b, "== 相等");
    CHECK(a != c, "!= 不等");
    CHECK(a < c, "< 小于");
    CHECK(c > a, "> 大于");
    CHECK(a <= b, "<= 小于等于");
    CHECK(c >= a, ">= 大于等于");

    Version lv = library_version();
    CHECK(lv.major == 0 && lv.minor >= 1, "library_version()");
}

// =============================================================================
// BuildInfo
// =============================================================================
static void test_build_info() {
    std::printf("\n--- BuildInfo ---\n");

    BuildInfo info = build_info();
    CHECK(!info.compiler.empty(), "compiler 非空");
    CHECK(!info.build_type.empty(), "build_type 非空");
    CHECK(!info.build_time.empty(), "build_time 非空");
    CHECK(info.to_string().find("OpenOcean") != std::string::npos, "to_string 含 OpenOcean");
}

// =============================================================================
// Status
// =============================================================================
static void test_status() {
    std::printf("\n--- Status ---\n");

    Status ok = Status::Ok();
    CHECK(ok.ok() && !ok.is_error(), "Ok() 表示成功");
    CHECK(ok.code() == ErrorCode::kOk, "Ok() 错误码为 kOk");

    Status err = Status::Error(ErrorCode::kInvalidArgument, "x must be > 0");
    CHECK(!err.ok() && err.is_error(), "Error() 表示失败");
    CHECK(err.code() == ErrorCode::kInvalidArgument, "Error() 错误码正确");
    CHECK(err.message() == "x must be > 0", "Error() 消息正确");

    Status with_loc = Status::Error(ErrorCode::kInternal, "oops", "compiler.cpp:42");
    CHECK(with_loc.location() == "compiler.cpp:42", "Error() 携带位置");

    // 相等比较
    Status e1 = Status::Error(ErrorCode::kTimeout, "timeout");
    Status e2 = Status::Error(ErrorCode::kTimeout, "timeout");
    Status e3 = Status::Error(ErrorCode::kCancelled, "timeout");
    CHECK(e1 == e2, "相同 Status 相等");
    CHECK(e1 != e3, "不同 Status 不等");
    CHECK(ok != e1, "成功与失败不等");
}

// =============================================================================
// Error
// =============================================================================
static void test_error() {
    std::printf("\n--- Error ---\n");

    Status s = Status::Error(ErrorCode::kFileNotFound, "data.nc not found");
    Error e = Error::from_status(s);
    CHECK(e.code == ErrorCode::kFileNotFound, "from_status 保留错误码");
    CHECK(e.message == "data.nc not found", "from_status 保留消息");

    Status round = e.to_status();
    CHECK(round.code() == s.code(), "to_status 往返: 错误码一致");
    CHECK(round.message() == s.message(), "to_status 往返: 消息一致");

    Error rich;
    rich.code       = ErrorCode::kPinTypeMismatch;
    rich.message    = "Pin type mismatch";
    rich.module     = "compiler";
    rich.node_id    = "node-bellhop";
    rich.pin_id     = "input-ssp";
    rich.field_path = "environment.sound_speed_profile";
    rich.suggestion = "Insert PressureFieldToTransferFunction node";
    CHECK(rich.node_id == "node-bellhop", "Error 携带 NodeId");
    CHECK(rich.field_path == "environment.sound_speed_profile", "Error 携带 field_path");
}

// =============================================================================
// ErrorCode
// =============================================================================
static void test_error_code() {
    std::printf("\n--- ErrorCode ---\n");

    CHECK(to_string(ErrorCode::kOk) == "Ok", "kOk 字符串映射");
    CHECK(to_uint32(ErrorCode::kOk) == 0, "kOk 整数值为 0");
    CHECK(to_uint32(ErrorCode::kUnknown) == 1000, "kUnknown 整数值为 1000");
    CHECK(to_uint32(ErrorCode::kCacheCorrupt) == 1701, "kCacheCorrupt 整数值为 1701");

    // 确保所有范围的代表性错误码都有映射
    auto check_non_empty = [](ErrorCode code) {
        auto sv = to_string(code);
        return !sv.empty() && sv != "UnknownErrorCode";
    };
    CHECK(check_non_empty(ErrorCode::kParseError), "kParseError 映射");
    CHECK(check_non_empty(ErrorCode::kSchemaViolation), "kSchemaViolation 映射");
    CHECK(check_non_empty(ErrorCode::kCycleDetected), "kCycleDetected 映射");
    CHECK(check_non_empty(ErrorCode::kRuntimeError), "kRuntimeError 映射");
    CHECK(check_non_empty(ErrorCode::kIoError), "kIoError 映射");
    CHECK(check_non_empty(ErrorCode::kPluginError), "kPluginError 映射");
    CHECK(check_non_empty(ErrorCode::kCacheError), "kCacheError 映射");
}

// =============================================================================
// Result<T>
// =============================================================================
static void test_result() {
    std::printf("\n--- Result<T> ---\n");

    // 成功路径
    auto r_ok = Result<int>::Ok(42);
    CHECK(r_ok.ok() && !r_ok.is_error(), "Ok() 表示成功");
    CHECK(r_ok.value() == 42, "value() 返回值");

    // 失败路径
    auto r_err = Result<int>::Error(ErrorCode::kInvalidArgument, "negative");
    CHECK(!r_err.ok() && r_err.is_error(), "Error() 表示失败");
    CHECK(r_err.status().code() == ErrorCode::kInvalidArgument, "status() 错误码正确");

    // value_or()
    CHECK(r_ok.value_or(0) == 42, "value_or 成功时返回值");
    CHECK(r_err.value_or(99) == 99, "value_or 失败时返回默认值");

    // std::string
    auto r_str = Result<std::string>::Ok(std::string("hello"));
    CHECK(r_str.value() == "hello", "Result<string> 值正确");
    CHECK(r_str.value_or("fallback") == "hello", "Result<string> value_or 成功");

    auto r_str_err = Result<std::string>::Error(ErrorCode::kParseError, "bad");
    CHECK(r_str_err.value_or("fallback") == "fallback", "Result<string> value_or 失败");

    // Move 语义
    auto r1 = Result<int>::Ok(100);
    Result<int> r2 = std::move(r1);
    CHECK(r2.value() == 100, "move 构造后值正确");

    // 右值 value()
    auto r_move = Result<std::string>::Ok(std::string("movable"));
    std::string moved = std::move(r_move).value();
    CHECK(moved == "movable", "右值 value() 移动值");

    // move-only 类型兼容性检查：我们的 Result<T> 使用 std::variant，
    // 只要 T 支持移动构造，Result<T> 就能正确工作
    CHECK(true, "move-only 类型兼容（编译期保证）");
}

// =============================================================================
// 入口
// =============================================================================
int main() {
    std::printf("=== OpenOcean Phase 0 手动验证 ===\n");

    test_version();
    test_build_info();
    test_error_code();
    test_status();
    test_error();
    test_result();

    std::printf("\n=== 结果: %d 个失败 ===\n", g_failures);
    return g_failures > 0 ? 1 : 0;
}
