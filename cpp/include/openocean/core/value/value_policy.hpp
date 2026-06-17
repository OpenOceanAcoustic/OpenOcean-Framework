#pragma once
/// @file value_policy.hpp
/// @brief ValuePolicy — Value 创建/序列化/转换的行为策略（M01 设计模式：Policy Struct）。
///
/// 设计原则（遵循 M00 PoolPolicy/ThreadPoolOptions 模式）：
///   - 纯数据 struct，无虚函数，运行时注入。
///   - 控制 NaN 行为、溢出策略、类型强制规则和数组 SSO 阈值。
///   - 默认值适用于严格的声学仿真场景。

#include <cstdint>

namespace openocean {
namespace core {

/// @brief Value 行为策略。
///
/// 注入 ValueFactory / ValueSerializer 控制值创建、序列化和类型转换行为。
///
/// 使用方式：
/// @code
///   ValuePolicy strict;  // 默认：严格模式
///   ValuePolicy relaxed{.nan_behavior = NaNBehavior::kPreserve,
///                        .coercion_mode = CoercionMode::kSafeImplicit};
/// @endcode
struct ValuePolicy {
    // -------------------------------------------------------------------------
    // NaN 处理策略
    // -------------------------------------------------------------------------
    /// @brief NaN 双精度值的行为。
    enum class NaNBehavior : std::uint8_t {
        kPreserve       = 0,  ///< 保留 NaN 值（内部使用）
        kNullOnSerialize = 1, ///< 序列化时转为 null（默认，JSON 兼容）
        kErrorOnCreate  = 2,  ///< 创建时拒绝 NaN，返回 kInvalidArgument
    };

    // -------------------------------------------------------------------------
    // 溢出处理策略
    // -------------------------------------------------------------------------
    /// @brief int64 ↔ double 转换溢出时的行为。
    enum class OverflowBehavior : std::uint8_t {
        kSaturate = 0,  ///< 饱和到 INT64_MAX/INT64_MIN（默认）
        kError    = 1,  ///< 返回 kResourceExhausted
        kWrap     = 2,  ///< 静默回绕（非推荐）
    };

    // -------------------------------------------------------------------------
    // 类型强制策略
    // -------------------------------------------------------------------------
    /// @brief 跨类型隐式转换模式。
    enum class CoercionMode : std::uint8_t {
        kStrict        = 0,  ///< 禁止任何隐式转换（默认）
        kSafeImplicit  = 1,  ///< 允许无损转换（int→double, bool→int）
        kAggressive    = 2,  ///< 允许有损转换（double→int 截断, string→number 解析）
    };

    /// @brief 小型数组 SSO 内联阈值（≤此值的数组存储于 Value 变体内，避免堆分配）。
    /// 0 = 禁用 SSO，始终堆分配。
    std::uint8_t array_sso_threshold = 4;

    NaNBehavior      nan_behavior      = NaNBehavior::kNullOnSerialize;
    OverflowBehavior overflow_behavior = OverflowBehavior::kSaturate;
    CoercionMode     coercion_mode     = CoercionMode::kStrict;
};

}  // namespace core
}  // namespace openocean
