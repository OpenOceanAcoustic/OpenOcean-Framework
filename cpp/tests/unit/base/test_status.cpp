#include "openocean/base/status.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace openocean;

TEST_CASE("ErrorCode maps known codes to stable labels", "[status][error_code]") {
    REQUIRE(to_string(ErrorCode::kOk) == "Ok");
    REQUIRE(to_string(ErrorCode::kInvalidArgument) == "InvalidArgument");
    REQUIRE(to_string(ErrorCode::kPaused) == "Paused");
    REQUIRE(to_string(ErrorCode::kCacheCorrupt) == "CacheCorrupt");
    REQUIRE(to_string(static_cast<ErrorCode>(999999)) == "UnknownErrorCode");
}

TEST_CASE("ErrorCode integral values are stable", "[status][error_code]") {
    REQUIRE(to_uint32(ErrorCode::kOk) == 0);
    REQUIRE(to_uint32(ErrorCode::kUnknown) == 1000);
    REQUIRE(to_uint32(ErrorCode::kPaused) == 1006);
    REQUIRE(to_uint32(ErrorCode::kCacheCorrupt) == 1701);
}

TEST_CASE("Paused status uses the cooperative lifecycle category", "[status][error_code]") {
    REQUIRE(categorize(ErrorCode::kPaused) == ErrorCategory::kCancelled);
}

TEST_CASE("Status Ok represents success", "[status]") {
    Status s = Status::Ok();
    REQUIRE(s.ok());
    REQUIRE_FALSE(s.is_error());
    REQUIRE(s.code() == ErrorCode::kOk);
    REQUIRE(s.message().empty());
}

TEST_CASE("Status Error represents failure", "[status]") {
    Status s = Status::Error(ErrorCode::kInvalidArgument, "x must be > 0");
    REQUIRE_FALSE(s.ok());
    REQUIRE(s.is_error());
    REQUIRE(s.code() == ErrorCode::kInvalidArgument);
    REQUIRE(s.message() == "x must be > 0");
}

TEST_CASE("Status Error can carry source location", "[status]") {
    Status s = Status::Error(ErrorCode::kInternal, "oops", "compiler.cpp:42");
    REQUIRE_FALSE(s.ok());
    REQUIRE(s.location() == "compiler.cpp:42");
    REQUIRE(s.message() == "oops");
}

TEST_CASE("Status equality compares code and message", "[status]") {
    Status a = Status::Error(ErrorCode::kTimeout, "timeout");
    Status b = Status::Error(ErrorCode::kTimeout, "timeout");
    Status c = Status::Error(ErrorCode::kCancelled, "timeout");

    REQUIRE(a == b);
    REQUIRE(a != c);
    REQUIRE(Status::Ok() != a);
}

TEST_CASE("Error can round trip through Status", "[status][error]") {
    Status original = Status::Error(ErrorCode::kFileNotFound, "data.nc not found");
    Error error = Error::from_status(original);
    Status round = error.to_status();

    REQUIRE(error.code == ErrorCode::kFileNotFound);
    REQUIRE(error.message == "data.nc not found");
    REQUIRE(error.module.empty());
    REQUIRE(error.node_id.empty());
    REQUIRE(round.code() == original.code());
    REQUIRE(round.message() == original.message());
}

TEST_CASE("Error can carry graph context", "[status][error]") {
    Error e;
    e.code = ErrorCode::kPinTypeMismatch;
    e.message = "Pin type mismatch";
    e.module = "compiler";
    e.node_id = "node-bellhop";
    e.pin_id = "input-ssp";
    e.field_path = "environment.sound_speed_profile";
    e.suggestion = "Insert PressureFieldToTransferFunction node";

    REQUIRE(e.code == ErrorCode::kPinTypeMismatch);
    REQUIRE(e.node_id == "node-bellhop");
    REQUIRE(e.field_path == "environment.sound_speed_profile");
    REQUIRE(e.suggestion.find("TransferFunction") != std::string::npos);
}

TEST_CASE("ErrorCode labels and categories cover the full stable enum",
          "[status][error_code][defensive]") {
    REQUIRE(to_string(ErrorCode::kUnknown) == "Unknown");
    REQUIRE(to_string(ErrorCode::kInternal) == "Internal");
    REQUIRE(to_string(ErrorCode::kNotImplemented) == "NotImplemented");
    REQUIRE(to_string(ErrorCode::kTimeout) == "Timeout");
    REQUIRE(to_string(ErrorCode::kCancelled) == "Cancelled");
    REQUIRE(to_string(ErrorCode::kParseError) == "ParseError");
    REQUIRE(to_string(ErrorCode::kJsonSyntax) == "JsonSyntax");
    REQUIRE(to_string(ErrorCode::kYamlSyntax) == "YamlSyntax");
    REQUIRE(to_string(ErrorCode::kFieldMissing) == "FieldMissing");
    REQUIRE(to_string(ErrorCode::kTypeMismatch) == "TypeMismatch");
    REQUIRE(to_string(ErrorCode::kSchemaViolation) == "SchemaViolation");
    REQUIRE(to_string(ErrorCode::kUnitMismatch) == "UnitMismatch");
    REQUIRE(to_string(ErrorCode::kCapabilityMissing) == "CapabilityMissing");
    REQUIRE(to_string(ErrorCode::kCycleDetected) == "CycleDetected");
    REQUIRE(to_string(ErrorCode::kPinTypeMismatch) == "PinTypeMismatch");
    REQUIRE(to_string(ErrorCode::kMissingDependency) == "MissingDependency");
    REQUIRE(to_string(ErrorCode::kRuntimeError) == "RuntimeError");
    REQUIRE(to_string(ErrorCode::kTaskFailed) == "TaskFailed");
    REQUIRE(to_string(ErrorCode::kResourceExhausted) == "ResourceExhausted");
    REQUIRE(to_string(ErrorCode::kIoError) == "IoError");
    REQUIRE(to_string(ErrorCode::kPermissionDenied) == "PermissionDenied");
    REQUIRE(to_string(ErrorCode::kPluginError) == "PluginError");
    REQUIRE(to_string(ErrorCode::kPluginNotFound) == "PluginNotFound");
    REQUIRE(to_string(ErrorCode::kPluginVersionMismatch) == "PluginVersionMismatch");
    REQUIRE(to_string(ErrorCode::kCacheError) == "CacheError");

    REQUIRE(categorize(ErrorCode::kOk) == ErrorCategory::kNone);
    REQUIRE(categorize(ErrorCode::kFieldMissing) == ErrorCategory::kUser);
    REQUIRE(categorize(ErrorCode::kPluginError) == ErrorCategory::kModel);
    REQUIRE(categorize(ErrorCode::kFileNotFound) == ErrorCategory::kSystem);
    REQUIRE(categorize(ErrorCode::kTimeout) == ErrorCategory::kSystem);
    REQUIRE(categorize(ErrorCode::kCacheCorrupt) == ErrorCategory::kSystem);
    REQUIRE(categorize(ErrorCode::kCancelled) == ErrorCategory::kCancelled);
    REQUIRE(categorize(ErrorCode::kInternal) == ErrorCategory::kInternal);
}
