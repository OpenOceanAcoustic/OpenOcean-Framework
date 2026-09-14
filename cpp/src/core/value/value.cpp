/// @file value.cpp — Strict Value JSON conversion.
#include "openocean/core/value/value.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

#include "openocean/core/value/json_value_detail.hpp"
#include "openocean/core/value/value_factory.hpp"
#include "openocean/core/value/value_serializer.hpp"

namespace openocean::core {
namespace {
using Json = nlohmann::json;

Json empty_array(const char* kind) {
    return Json{{"$openocean.value", kind}, {"value", Json::array()}};
}

Value decode(const Json& json) {
    if (json.is_null()) return Value::null();
    if (json.is_boolean()) return Value::from_bool(json.get<bool>());
    if (json.is_number_integer()) return Value::from_int64(json.get<std::int64_t>());
    if (json.is_number_float()) return Value::from_float64(json.get<double>());
    if (json.is_string()) return Value::from_string(json.get<std::string>());
    if (json.is_object()) {
        // JSON [] carries no element type. Only empty arrays use this envelope;
        // nonempty arrays retain their ordinary JSON representation.
        if (json.size() != 2 || !json.contains("$openocean.value") ||
            !json.at("$openocean.value").is_string() || !json.contains("value") ||
            !json.at("value").is_array() || !json.at("value").empty())
            throw std::invalid_argument("Unsupported Value JSON object");
        const auto kind = json.at("$openocean.value").get<std::string>();
        if (kind == "Float64Array") return Value::from_float64_array({});
        if (kind == "Int64Array") return Value::from_int64_array({});
        if (kind == "StringArray") return Value::from_string_array({});
        throw std::invalid_argument("Unknown Value array type");
    }
    if (json.is_array()) {
        if (json.empty()) return Value::from_float64_array({});
        const auto& first = json.front();
        if (first.is_number_integer() &&
            std::all_of(json.begin(), json.end(),
                        [](const Json& item) { return item.is_number_integer(); }))
            return Value::from_int64_array(json.get<std::vector<std::int64_t>>());
        if (first.is_number_float() && std::all_of(json.begin(), json.end(), [](const Json& item) {
                return item.is_number_float();
            }))
            return Value::from_float64_array(json.get<std::vector<double>>());
        if (first.is_string() && std::all_of(json.begin(), json.end(),
                                             [](const Json& item) { return item.is_string(); }))
            return Value::from_string_array(json.get<std::vector<std::string>>());
        throw std::invalid_argument(
            "Value arrays require homogeneous int64, float64, or string elements");
    }
    throw std::invalid_argument("Unsupported Value JSON type");
}
}  // namespace

ValueType Value::type() const noexcept {
    constexpr std::array types{ValueType::kNull,       ValueType::kBool,
                               ValueType::kInt64,      ValueType::kFloat64,
                               ValueType::kString,     ValueType::kFloat64Array,
                               ValueType::kInt64Array, ValueType::kStringArray};
    return data_.valueless_by_exception() ? ValueType::kNull : types[data_.index()];
}

nlohmann::json Value::to_json_object() const {
    return std::visit(
        [](const auto& item) -> Json {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, std::vector<double>>) {
                if (item.empty()) return empty_array("Float64Array");
                for (auto number : item)
                    if (!std::isfinite(number)) throw std::invalid_argument("Nonfinite Value");
            } else if constexpr (std::is_same_v<T, std::vector<std::int64_t>>) {
                if (item.empty()) return empty_array("Int64Array");
            } else if constexpr (std::is_same_v<T, std::vector<std::string>>) {
                if (item.empty()) return empty_array("StringArray");
            } else if constexpr (std::is_same_v<T, double>) {
                if (!std::isfinite(item)) throw std::invalid_argument("Nonfinite Value");
            }
            return Json(item);
        },
        data_);
}
Result<Value> Value::from_json_object(const Json& json) try {
    io::JsonParseOptions options;
    options.numeric_policy = io::JsonNumericPolicy::kSignedOnly;
    auto status = io::validate_json(json, options);
    if (!status.ok()) return Result<Value>::Error(status);
    return Result<Value>::Ok(decode(json));
} catch (const std::exception& e) {
    return Result<Value>::Error(ErrorCode::kParseError, e.what());
}

std::string Value::to_json() const { return JsonValueSerializer{}.serialize(*this); }
Value Value::from_json(std::string_view json) {
    auto result = DefaultValueFactory{}.from_json(json);
    if (!result.ok()) throw std::invalid_argument(result.status().message());
    return std::move(result).value();
}

std::string JsonValueSerializer::serialize(const Value& value) const {
    return std::visit(
        [this](const auto& item) -> std::string {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, double>) {
                if (std::isnan(item) &&
                    policy_.nan_behavior == ValuePolicy::NaNBehavior::kNullOnSerialize)
                    return "null";  // Explicit policy, never used to repair malformed input.
                if (!std::isfinite(item))
                    throw std::invalid_argument("Nonfinite Value cannot be represented by JSON");
            } else if constexpr (std::is_same_v<T, std::vector<double>>) {
                if (item.empty()) return empty_array("Float64Array").dump();
                if (!std::all_of(item.begin(), item.end(),
                                 [](double number) { return std::isfinite(number); }))
                    throw std::invalid_argument("Nonfinite array cannot be represented by JSON");
            } else if constexpr (std::is_same_v<T, std::vector<std::int64_t>>) {
                if (item.empty()) return empty_array("Int64Array").dump();
            } else if constexpr (std::is_same_v<T, std::vector<std::string>>) {
                if (item.empty()) return empty_array("StringArray").dump();
            }
            return Json(item).dump();
        },
        value.variant());
}
Result<Value> JsonValueSerializer::deserialize(std::string_view data) const {
    return DefaultValueFactory{policy_}.from_json(data);
}

Value DefaultValueFactory::create_null() const noexcept { return Value::null(); }
Value DefaultValueFactory::create_bool(bool v) const noexcept { return Value::from_bool(v); }
Value DefaultValueFactory::create_int64(std::int64_t v) const noexcept {
    return Value::from_int64(v);
}
Result<Value> DefaultValueFactory::create_float64(double v) const noexcept {
    if (std::isnan(v) && policy_.nan_behavior == ValuePolicy::NaNBehavior::kErrorOnCreate)
        return Result<Value>::Error(ErrorCode::kInvalidArgument, "NaN");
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
    try {
        return Result<Value>::Ok(decode(detail::parse_value_json(json)));
    } catch (const std::exception& error) {
        return Result<Value>::Error(ErrorCode::kParseError, error.what());
    }
}
}  // namespace openocean::core
