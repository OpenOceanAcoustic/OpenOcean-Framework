#pragma once
/// @file unit.hpp
/// @brief Unit — SI 量纲物理单位（M01 Core Datatypes）。
///
/// 设计原则（遵循 M00 设计模式）：
///   - 不可变值对象：7 维 SI 量纲 + 10^scale 缩放因子，std::int8_t 位压缩为 8 字节。
///   - 11 种海洋声学预设单位（m/s, Hz, kHz, Pa, μPa, dB 等）。
///   - 单位复合（* /）支持量纲运算，转换因子支持量纲检查。
///   - 全部方法 noexcept + constexpr 友好。
///
/// 设计模式：Value Object（不可变值对象）+ Registry（UnitRegistry）
///
/// @see core/unit/unit_registry.hpp — 名称↔Unit 注册表
/// @see core/unit/unit_traits.hpp  — CRTP 编译期单位推导
/// @see core/unit/unit_policy.hpp  — 单位转换策略

#include <cstdint>
#include <string>
#include <string_view>

namespace openocean {
namespace core {

/// @brief 物理单位——SI 量纲 + 缩放因子。
///
/// 内部表示：6×int8_t 量纲指数 + int8_t 缩放因子 = 7 字节（对齐 8 字节）。
/// 例如：m/s = (M=1, S=−1), kHz = (S=−1) × 10^3
class Unit {
public:
    /// @brief 默认构造：无量纲。
    constexpr Unit() noexcept = default;

    // ---- 工厂：SI 基本单位 ----
    [[nodiscard]] static constexpr Unit dimensionless() noexcept { return Unit{}; }
    [[nodiscard]] static constexpr Unit meters()      noexcept { Unit u; u.meter_ = 1;  return u; }
    [[nodiscard]] static constexpr Unit seconds()     noexcept { Unit u; u.second_ = 1; return u; }
    [[nodiscard]] static constexpr Unit kilograms()   noexcept { Unit u; u.kg_ = 1;     return u; }
    [[nodiscard]] static constexpr Unit amperes()     noexcept { Unit u; u.ampere_ = 1; return u; }
    [[nodiscard]] static constexpr Unit kelvin()      noexcept { Unit u; u.kelvin_ = 1; return u; }

    // ---- 工厂：海洋声学常用单位 ----
    [[nodiscard]] static Unit meters_per_second() noexcept;
    [[nodiscard]] static Unit hertz() noexcept;
    [[nodiscard]] static Unit kilohertz() noexcept;
    [[nodiscard]] static Unit pascals() noexcept;
    [[nodiscard]] static Unit micropascals() noexcept;
    [[nodiscard]] static Unit decibels() noexcept;
    [[nodiscard]] static Unit degrees() noexcept;
    [[nodiscard]] static Unit meters_per_second_squared() noexcept;
    [[nodiscard]] static Unit kg_per_cubic_meter() noexcept;
    [[nodiscard]] static Unit watts_per_square_meter() noexcept;
    [[nodiscard]] static Unit nepers_per_meter() noexcept;

    // ---- 自定义单位 ----
    [[nodiscard]] static constexpr Unit custom(
        int m, int kg, int s, int a, int k, int scale_factor = 0) noexcept {
        Unit u;
        u.meter_  = static_cast<std::int8_t>(m);
        u.kg_     = static_cast<std::int8_t>(kg);
        u.second_ = static_cast<std::int8_t>(s);
        u.ampere_ = static_cast<std::int8_t>(a);
        u.kelvin_ = static_cast<std::int8_t>(k);
        u.scale_factor_ = static_cast<std::int8_t>(scale_factor);
        return u;
    }

    // ---- 查询 ----
    [[nodiscard]] constexpr int meter_exp()  const noexcept { return meter_; }
    [[nodiscard]] constexpr int kg_exp()     const noexcept { return kg_; }
    [[nodiscard]] constexpr int second_exp() const noexcept { return second_; }
    [[nodiscard]] constexpr int ampere_exp() const noexcept { return ampere_; }
    [[nodiscard]] constexpr int kelvin_exp() const noexcept { return kelvin_; }
    [[nodiscard]] constexpr int scale_factor() const noexcept { return scale_factor_; }
    [[nodiscard]] constexpr bool is_dimensionless() const noexcept {
        return meter_ == 0 && kg_ == 0 && second_ == 0 && ampere_ == 0 && kelvin_ == 0;
    }

    // ---- 哈希（供 unordered_map 使用）----
    [[nodiscard]] std::size_t hash() const noexcept;

    // ---- 比较 ----
    [[nodiscard]] bool operator==(const Unit& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const Unit& rhs) const noexcept { return !(*this == rhs); }

    // ---- 复合运算 ----
    [[nodiscard]] Unit operator*(const Unit& rhs) const noexcept;
    [[nodiscard]] Unit operator/(const Unit& rhs) const noexcept;

    // ---- 转换 ----
    /// @brief 计算转换因子：1 unit = factor * target。
    /// @return 如果量纲不同返回 NaN。
    [[nodiscard]] double conversion_factor_to(const Unit& target) const noexcept;

    // ---- 序列化 ----
    [[nodiscard]] std::string to_string() const;
    [[nodiscard]] static Unit from_string(std::string_view str) noexcept;

private:
    std::int8_t meter_  = 0, kg_ = 0, second_ = 0, ampere_ = 0, kelvin_ = 0;
    std::int8_t scale_factor_ = 0;
};

}  // namespace core
}  // namespace openocean
