/// @file status.cpp
/// @brief Status 和 Error 的实现 — 完整上下文往返。
///
/// P0 修复：from_status / to_status 保留所有字段（module/node/pin/field/suggestion）。

#include "openocean/base/status.hpp"

#include <utility>

namespace openocean {

std::string_view to_string(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::kOk:
            return "Ok";
        case ErrorCode::kUnknown:
            return "Unknown";
        case ErrorCode::kInternal:
            return "Internal";
        case ErrorCode::kInvalidArgument:
            return "InvalidArgument";
        case ErrorCode::kNotImplemented:
            return "NotImplemented";
        case ErrorCode::kTimeout:
            return "Timeout";
        case ErrorCode::kCancelled:
            return "Cancelled";
        case ErrorCode::kPaused:
            return "Paused";
        case ErrorCode::kParseError:
            return "ParseError";
        case ErrorCode::kJsonSyntax:
            return "JsonSyntax";
        case ErrorCode::kYamlSyntax:
            return "YamlSyntax";
        case ErrorCode::kFieldMissing:
            return "FieldMissing";
        case ErrorCode::kTypeMismatch:
            return "TypeMismatch";
        case ErrorCode::kSchemaViolation:
            return "SchemaViolation";
        case ErrorCode::kUnitMismatch:
            return "UnitMismatch";
        case ErrorCode::kCapabilityMissing:
            return "CapabilityMissing";
        case ErrorCode::kCycleDetected:
            return "CycleDetected";
        case ErrorCode::kPinTypeMismatch:
            return "PinTypeMismatch";
        case ErrorCode::kMissingDependency:
            return "MissingDependency";
        case ErrorCode::kRuntimeError:
            return "RuntimeError";
        case ErrorCode::kTaskFailed:
            return "TaskFailed";
        case ErrorCode::kResourceExhausted:
            return "ResourceExhausted";
        case ErrorCode::kIoError:
            return "IoError";
        case ErrorCode::kFileNotFound:
            return "FileNotFound";
        case ErrorCode::kPermissionDenied:
            return "PermissionDenied";
        case ErrorCode::kPluginError:
            return "PluginError";
        case ErrorCode::kPluginNotFound:
            return "PluginNotFound";
        case ErrorCode::kPluginVersionMismatch:
            return "PluginVersionMismatch";
        case ErrorCode::kCacheError:
            return "CacheError";
        case ErrorCode::kCacheCorrupt:
            return "CacheCorrupt";
    }
    return "UnknownErrorCode";
}

// =============================================================================
// Status 工厂
// =============================================================================

Status Status::Ok() noexcept { return Status{}; }

Status Status::Error(ErrorCode code, std::string message) noexcept {
    Status s;
    s.code_ = code;
    s.message_ = std::move(message);
    return s;
}

Status Status::Error(ErrorCode code, std::string message, std::string location) noexcept {
    Status s;
    s.code_ = code;
    s.message_ = std::move(message);
    s.location_ = std::move(location);
    return s;
}

Status Status::Error(ErrorCode code, std::string message, std::string location, std::string node_id,
                     std::string pin_id, std::string field_path, std::string suggestion) noexcept {
    Status s;
    s.code_ = code;
    s.message_ = std::move(message);
    s.location_ = std::move(location);
    s.node_id_ = std::move(node_id);
    s.pin_id_ = std::move(pin_id);
    s.field_path_ = std::move(field_path);
    s.suggestion_ = std::move(suggestion);
    return s;
}

// =============================================================================
// Error ↔ Status 双向转换（零信息丢失）
// =============================================================================

Error Error::from_status(const Status& status) noexcept {
    Error e;
    e.code = status.code();
    e.message = status.message();
    e.module = status.location();  // location → module（语义映射）
    e.node_id = status.node_id();
    e.pin_id = status.pin_id();
    e.field_path = status.field_path();
    e.suggestion = status.suggestion();
    return e;
}

Status Error::to_status() const noexcept {
    Status s;
    s = Status::Error(code, message,
                      module,  // module → location
                      node_id, pin_id, field_path, suggestion);
    return s;
}

// =============================================================================
// ErrorCategory
// =============================================================================

ErrorCategory categorize(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::kOk:
            return ErrorCategory::kNone;
        case ErrorCode::kInvalidArgument:
        case ErrorCode::kFieldMissing:
        case ErrorCode::kTypeMismatch:
        case ErrorCode::kSchemaViolation:
        case ErrorCode::kUnitMismatch:
        case ErrorCode::kPinTypeMismatch:
            return ErrorCategory::kUser;
        case ErrorCode::kPluginError:
        case ErrorCode::kPluginNotFound:
        case ErrorCode::kPluginVersionMismatch:
        case ErrorCode::kTaskFailed:
        case ErrorCode::kCapabilityMissing:
            return ErrorCategory::kModel;
        case ErrorCode::kIoError:
        case ErrorCode::kFileNotFound:
        case ErrorCode::kPermissionDenied:
        case ErrorCode::kTimeout:
        case ErrorCode::kResourceExhausted:
        case ErrorCode::kCacheCorrupt:
            return ErrorCategory::kSystem;
        case ErrorCode::kCancelled:
        case ErrorCode::kPaused:
            return ErrorCategory::kCancelled;
        default:
            return ErrorCategory::kInternal;
    }
}

}  // namespace openocean
