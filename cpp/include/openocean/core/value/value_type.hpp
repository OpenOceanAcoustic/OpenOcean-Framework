#pragma once
/// @file value_type.hpp
/// @brief ValueType — OpenOcean 核心数据类型枚举（M01 Core Datatypes）。
///
/// 设计原则（遵循 M00 枚举命名：kPascalCase）：
///   - 8 种基本类型覆盖海洋声学仿真全部标量/数组需求。
///   - 每个 Value 实例携带一个 ValueType 标签，支持类型安全的分派访问。
///   - ParameterSet 不在 Value 变体中——作为独立键值容器避免循环依赖。
///
/// @see core/value/value.hpp — Value 类型安全变体
/// @see core/parameter/parameter_set.hpp — ParameterSet 键值容器

#include <cstdint>
#include <string_view>

namespace openocean {
namespace core {

/// @brief 核心数据类型枚举（8 种基本类型）。
enum class ValueType : std::uint8_t {
    kNull = 0,          ///< 空值 / 未设置
    kBool = 1,          ///< 布尔值
    kInt64 = 2,         ///< 64 位有符号整数
    kFloat64 = 3,       ///< 64 位双精度浮点（IEEE 754）
    kString = 4,        ///< UTF-8 字符串
    kFloat64Array = 5,  ///< 双精度浮点数组（连续内存，移动语义）
    kInt64Array = 6,    ///< 64 位整数数组（连续内存）
    kStringArray = 7,   ///< 字符串数组
};

/// @brief 返回 ValueType 的可读名称（用于日志/诊断）。
[[nodiscard]] constexpr std::string_view to_string(ValueType type) noexcept {
    switch (type) {
        case ValueType::kNull:
            return "Null";
        case ValueType::kBool:
            return "Bool";
        case ValueType::kInt64:
            return "Int64";
        case ValueType::kFloat64:
            return "Float64";
        case ValueType::kString:
            return "String";
        case ValueType::kFloat64Array:
            return "Float64Array";
        case ValueType::kInt64Array:
            return "Int64Array";
        case ValueType::kStringArray:
            return "StringArray";
    }
    return "Unknown";
}

}  // namespace core
}  // namespace openocean
