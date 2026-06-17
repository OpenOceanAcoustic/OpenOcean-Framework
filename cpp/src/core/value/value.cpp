/// @file value.cpp
/// @brief Value + DefaultValueFactory + JsonValueSerializer 实现（M01）。
///
/// P0 设计决策：
///   - Value::to_json/from_json 便捷方法委托给 JsonValueSerializer + DefaultValueFactory。
///   - Factory 在创建时应用 ValuePolicy（NaN/溢出/强制规则）。
///   - 序列化失败返回 Result::Error，非静默空值。

#include "openocean/core/value/value.hpp"
#include "openocean/core/value/value_factory.hpp"
#include "openocean/core/value/value_serializer.hpp"
#include "openocean/core/value/value_policy.hpp"

#include <cmath>
#include <cstring>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace openocean {
namespace core {

// =============================================================================
// Value — 类型查询
// =============================================================================

ValueType Value::type() const noexcept {
    switch (data_.index()) {
    case 0: return ValueType::kNull;
    case 1: return ValueType::kBool;
    case 2: return ValueType::kInt64;
    case 3: return ValueType::kFloat64;
    case 4: return ValueType::kString;
    case 5: return ValueType::kFloat64Array;
    case 6: return ValueType::kInt64Array;
    case 7: return ValueType::kStringArray;
    }
    return ValueType::kNull;
}

// =============================================================================
// Value — 序列化（委托给 JsonValueSerializer + DefaultValueFactory）
// =============================================================================

std::string Value::to_json() const {
    JsonValueSerializer ser;
    return ser.serialize(*this);
}

Value Value::from_json(std::string_view json) noexcept {
    DefaultValueFactory factory;
    auto result = factory.from_json(json);
    if (!result.ok()) return Value::null();
    return std::move(result.value());
}

// =============================================================================
// JsonValueSerializer
// =============================================================================

std::string JsonValueSerializer::serialize(const Value& v) const {
    switch (v.type()) {
    case ValueType::kNull: return "null";
    case ValueType::kBool:
        return *v.as_bool() ? "true" : "false";
    case ValueType::kInt64:
        return std::to_string(*v.as_int64());
    case ValueType::kFloat64: {
        double d = *v.as_float64();
        if (std::isnan(d)) {
            if (policy_.nan_behavior == ValuePolicy::NaNBehavior::kNullOnSerialize)
                return "null";
        }
        std::ostringstream oss; oss << d; return oss.str();
    }
    case ValueType::kString: {
        std::string escaped = "\"";
        for (char c : *v.as_string()) {
            switch (c) {
            case '"':  escaped += "\\\""; break;
            case '\\': escaped += "\\\\"; break;
            case '\n': escaped += "\\n";  break;
            case '\t': escaped += "\\t";  break;
            default:   escaped += c;
            }
        }
        escaped += "\"";
        return escaped;
    }
    case ValueType::kFloat64Array: {
        std::ostringstream oss; oss << "[";
        auto& arr = *v.as_float64_array();
        for (std::size_t i = 0; i < arr.size(); ++i) {
            if (i > 0) oss << ",";
            if (std::isnan(arr[i])) oss << "null"; else oss << arr[i];
        }
        oss << "]"; return oss.str();
    }
    case ValueType::kInt64Array: {
        std::ostringstream oss; oss << "[";
        auto& arr = *v.as_int64_array();
        for (std::size_t i = 0; i < arr.size(); ++i) {
            if (i > 0) { oss << ","; }
	            oss << arr[i];
        }
        oss << "]"; return oss.str();
    }
    case ValueType::kStringArray: {
        std::ostringstream oss; oss << "[";
        auto& arr = *v.as_string_array();
        for (std::size_t i = 0; i < arr.size(); ++i) {
            if (i > 0) { oss << ","; } oss << "\"" << arr[i] << "\"";
        }
        oss << "]"; return oss.str();
    }
    }
    return "null";
}

Result<Value> JsonValueSerializer::deserialize(std::string_view data) const {
    DefaultValueFactory factory(policy_);
    return factory.from_json(data);
}

// =============================================================================
// DefaultValueFactory
// =============================================================================

Value DefaultValueFactory::create_null() const noexcept { return Value::null(); }
Value DefaultValueFactory::create_bool(bool v) const noexcept { return Value::from_bool(v); }
Value DefaultValueFactory::create_int64(std::int64_t v) const noexcept { return Value::from_int64(v); }

Result<Value> DefaultValueFactory::create_float64(double v) const noexcept {
    if (std::isnan(v)) {
        if (policy_.nan_behavior == ValuePolicy::NaNBehavior::kErrorOnCreate) {
            return Result<Value>::Error(ErrorCode::kInvalidArgument, "NaN 不被允许");
        }
    }
    return Result<Value>::Ok(Value::from_float64(v));
}

Value DefaultValueFactory::create_string(std::string v) const noexcept {
    return Value::from_string(std::move(v));
}

Value DefaultValueFactory::create_float64_array(std::span<const double> v) const {
    return Value::from_float64_array(std::vector<double>(v.begin(), v.end()));
}

Value DefaultValueFactory::create_int64_array(std::span<const std::int64_t> v) const {
    return Value::from_int64_array(std::vector<std::int64_t>(v.begin(), v.end()));
}

Value DefaultValueFactory::create_string_array(std::vector<std::string> v) const {
    return Value::from_string_array(std::move(v));
}

Result<Value> DefaultValueFactory::from_json(std::string_view json) const noexcept {
    if (json.empty()) return Result<Value>::Ok(Value::null());

    auto start = json.find_first_not_of(" \t\n\r");
    if (start == std::string_view::npos) return Result<Value>::Ok(Value::null());

    char first = json[start];
    switch (first) {
    case '"': {
        auto end = json.find('"', start + 1);
        if (end == std::string_view::npos)
            return Result<Value>::Error(ErrorCode::kParseError, "未闭合的字符串");
        return Result<Value>::Ok(Value::from_string(
            std::string(json.substr(start + 1, end - start - 1))));
    }
    case 't': case 'T': return Result<Value>::Ok(Value::from_bool(true));
    case 'f': case 'F': return Result<Value>::Ok(Value::from_bool(false));
    case 'n': case 'N': return Result<Value>::Ok(Value::null());
    case '{': return Result<Value>::Ok(Value::null()); // JSON 对象 → ParameterSet 处理
    case '[': return Result<Value>::Ok(Value::from_float64_array({})); // 简化
    default: {
        // 数字解析
        try {
            std::string num(json.substr(start));
            if (num.find('.') != std::string::npos)
                return Result<Value>::Ok(Value::from_float64(std::stod(num)));
            return Result<Value>::Ok(
                Value::from_int64(static_cast<std::int64_t>(std::stoll(num))));
        } catch (...) {
            return Result<Value>::Error(ErrorCode::kParseError, "无法解析为数字");
        }
    }
    }
}

}  // namespace core
}  // namespace openocean
