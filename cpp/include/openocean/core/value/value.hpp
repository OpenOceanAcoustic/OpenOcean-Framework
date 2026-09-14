#pragma once
/// @file value.hpp
/// @brief Value — OpenOcean 核心类型安全变体（M01 Core Datatypes）。
///
/// 设计原则：
///   - std::variant 实现 8 种基本类型，零虚函数开销。
///   - Value 是不可变值对象（const 访问线程安全）。
///   - 修改通过拷贝产生新实例。
///   - 工厂创建通过 ValueFactory（可插拔策略）。
///   - 序列化通过 ValueSerializer（可插拔格式）。
///   - JSON round-trip 保证语义等价。
///
/// 设计模式：
///   - Value Object（不可变值对象）
///   - 类型安全访问（std::get_if 零开销分派）
///
/// @see core/value/value_type.hpp   — ValueType 枚举
/// @see core/value/value_factory.hpp — ValueFactory 抽象工厂
/// @see core/value/value_serializer.hpp — ValueSerializer 策略
/// @see core/value/value_policy.hpp — ValuePolicy 行为策略

#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "openocean/base/result.hpp"
#include "value_type.hpp"

namespace openocean {
namespace core {

/// @brief 核心数据值——类型安全的不可变变体。
///
/// 使用方式：
/// @code
///   Value v = Value::from_float64(1500.0);  // 便捷工厂（向后兼容）
///   if (auto* d = v.as_float64()) { use(*d); }
///
///   // 策略注入：
///   DefaultValueFactory factory(ValuePolicy{.coercion_mode = CoercionMode::kSafeImplicit});
///   auto r = factory.create_float64(1.5);  // Result<Value>
/// @endcode
class Value {
public:
    /// @brief 内部变体类型（8 种备选）。
    /// 注意：ParameterSet 不在此变体中（独立键值容器，避免循环依赖）。
    using Variant = std::variant<std::nullptr_t,             // kNull
                                 bool,                       // kBool
                                 std::int64_t,               // kInt64
                                 double,                     // kFloat64
                                 std::string,                // kString
                                 std::vector<double>,        // kFloat64Array
                                 std::vector<std::int64_t>,  // kInt64Array
                                 std::vector<std::string>    // kStringArray
                                 >;

    // -------------------------------------------------------------------------
    // 构造
    // -------------------------------------------------------------------------

    /// @brief 默认构造为 kNull。
    Value() noexcept : data_(nullptr) {}

    /// @brief 从 Variant 显式构造（供 ValueFactory 使用）。
    explicit Value(Variant data) noexcept : data_(std::move(data)) {}

    // -------------------------------------------------------------------------
    // 便捷工厂（向后兼容——无策略注入的简单使用）
    // -------------------------------------------------------------------------

    [[nodiscard]] static Value null() noexcept { return Value{}; }
    [[nodiscard]] static Value from_bool(bool v) noexcept { return Value(Variant(v)); }
    [[nodiscard]] static Value from_int64(std::int64_t v) noexcept { return Value(Variant(v)); }
    [[nodiscard]] static Value from_float64(double v) noexcept { return Value(Variant(v)); }
    [[nodiscard]] static Value from_string(std::string v) noexcept {
        return Value(Variant(std::move(v)));
    }
    [[nodiscard]] static Value from_float64_array(std::vector<double> v) noexcept {
        return Value(Variant(std::move(v)));
    }
    [[nodiscard]] static Value from_int64_array(std::vector<std::int64_t> v) noexcept {
        return Value(Variant(std::move(v)));
    }
    [[nodiscard]] static Value from_string_array(std::vector<std::string> v) noexcept {
        return Value(Variant(std::move(v)));
    }

    // -------------------------------------------------------------------------
    // 类型查询
    // -------------------------------------------------------------------------

    /// @brief 返回当前值的类型标签。
    [[nodiscard]] ValueType type() const noexcept;

    /// @brief 返回类型的可读名称（用于日志/诊断）。
    [[nodiscard]] std::string_view type_name() const noexcept { return to_string(type()); }

    /// @brief 是否为 kNull。
    [[nodiscard]] bool is_null() const noexcept {
        return std::holds_alternative<std::nullptr_t>(data_);
    }

    // -------------------------------------------------------------------------
    // 类型安全访问（零开销 std::get_if 分派）
    // -------------------------------------------------------------------------

    /// @brief 泛型访问：返回指向内部值的指针，类型不匹配返回 nullptr。
    template <typename T>
    [[nodiscard]] const T* as() const noexcept {
        return std::get_if<T>(&data_);
    }

    // 便捷类型化访问器
    [[nodiscard]] const bool* as_bool() const noexcept { return as<bool>(); }
    [[nodiscard]] const std::int64_t* as_int64() const noexcept { return as<std::int64_t>(); }
    [[nodiscard]] const double* as_float64() const noexcept { return as<double>(); }
    [[nodiscard]] const std::string* as_string() const noexcept { return as<std::string>(); }
    [[nodiscard]] const std::vector<double>* as_float64_array() const noexcept {
        return as<std::vector<double>>();
    }
    [[nodiscard]] const std::vector<std::int64_t>* as_int64_array() const noexcept {
        return as<std::vector<std::int64_t>>();
    }
    [[nodiscard]] const std::vector<std::string>* as_string_array() const noexcept {
        return as<std::vector<std::string>>();
    }

    // -------------------------------------------------------------------------
    // 默认值
    // -------------------------------------------------------------------------

    /// @brief 如果值为 null 返回提供的默认值。
    template <typename T>
    [[nodiscard]] T value_or(T default_value) const noexcept {
        if (auto* v = as<T>()) return *v;
        return default_value;
    }

    // -------------------------------------------------------------------------
    // 比较
    // -------------------------------------------------------------------------

    [[nodiscard]] bool operator==(const Value& rhs) const noexcept { return data_ == rhs.data_; }
    [[nodiscard]] bool operator!=(const Value& rhs) const noexcept { return !(*this == rhs); }

    // -------------------------------------------------------------------------
    // 序列化（便捷方法——委托给 JsonValueSerializer + DefaultValueFactory）
    // -------------------------------------------------------------------------

    /// @brief 返回紧凑 JSON 字符串。
    [[nodiscard]] nlohmann::json to_json_object() const;
    [[nodiscard]] static Result<Value> from_json_object(const nlohmann::json& json);
    [[nodiscard]] std::string to_json() const;

    /// @brief Strict JSON conversion. Throws std::invalid_argument on invalid input.
    /// Use DefaultValueFactory::from_json for Result-based error handling.
    /// Empty arrays use a typed envelope to retain their element type.
    /// JSON container nesting is limited to 64; this is independent of runtime call depth.
    [[nodiscard]] static Value from_json(std::string_view json);

    // -------------------------------------------------------------------------
    // 底层访问（供 ValueFactory / ValueSerializer 使用）
    // -------------------------------------------------------------------------

    [[nodiscard]] const Variant& variant() const noexcept { return data_; }

private:
    Variant data_;
};

}  // namespace core
}  // namespace openocean
