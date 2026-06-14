/// @file status.cpp
/// @brief ErrorCode、Status、Error 的具体实现。

#include "openocean/base/status.hpp"

namespace openocean {

// =============================================================================
// ErrorCode → 字符串映射表
// =============================================================================

std::string_view to_string(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::kOk:                return "Ok";

    case ErrorCode::kUnknown:           return "Unknown";
    case ErrorCode::kInternal:          return "Internal";
    case ErrorCode::kInvalidArgument:   return "InvalidArgument";
    case ErrorCode::kNotImplemented:    return "NotImplemented";
    case ErrorCode::kTimeout:           return "Timeout";
    case ErrorCode::kCancelled:         return "Cancelled";

    case ErrorCode::kParseError:        return "ParseError";
    case ErrorCode::kJsonSyntax:        return "JsonSyntax";
    case ErrorCode::kYamlSyntax:        return "YamlSyntax";
    case ErrorCode::kFieldMissing:      return "FieldMissing";
    case ErrorCode::kTypeMismatch:      return "TypeMismatch";

    case ErrorCode::kSchemaViolation:   return "SchemaViolation";
    case ErrorCode::kUnitMismatch:      return "UnitMismatch";
    case ErrorCode::kCapabilityMissing: return "CapabilityMissing";

    case ErrorCode::kCycleDetected:     return "CycleDetected";
    case ErrorCode::kPinTypeMismatch:   return "PinTypeMismatch";
    case ErrorCode::kMissingDependency: return "MissingDependency";

    case ErrorCode::kRuntimeError:      return "RuntimeError";
    case ErrorCode::kTaskFailed:        return "TaskFailed";
    case ErrorCode::kResourceExhausted: return "ResourceExhausted";

    case ErrorCode::kIoError:           return "IoError";
    case ErrorCode::kFileNotFound:      return "FileNotFound";
    case ErrorCode::kPermissionDenied:  return "PermissionDenied";

    case ErrorCode::kPluginError:       return "PluginError";
    case ErrorCode::kPluginNotFound:    return "PluginNotFound";
    case ErrorCode::kPluginVersionMismatch: return "PluginVersionMismatch";

    case ErrorCode::kCacheError:        return "CacheError";
    case ErrorCode::kCacheCorrupt:      return "CacheCorrupt";
    }

    return "UnknownErrorCode";  // 防御性分支：不应到达
}

// =============================================================================
// Status
// =============================================================================

Status Status::Ok() noexcept {
    return Status{};  // 默认构造即为 ok 状态
}

Status Status::Error(ErrorCode code, std::string message) noexcept {
    Status s;
    s.code_    = code;
    s.message_ = std::move(message);
    return s;
}

Status Status::Error(ErrorCode code,
                     std::string message,
                     std::string location) noexcept {
    Status s;
    s.code_     = code;
    s.message_  = std::move(message);
    s.location_ = std::move(location);
    return s;
}

// =============================================================================
// Error
// =============================================================================

Error Error::from_status(Status status) noexcept {
    Error e;
    e.code    = status.code();
    e.message = status.message();
    return e;
}

Status Error::to_status() const noexcept {
    return Status::Error(code, message);
}

}  // namespace openocean
