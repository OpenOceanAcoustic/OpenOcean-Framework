#pragma once
/// @file unit.hpp
/// @brief Unit — SI 量纲物理单位 + 语义标签（M01 Core Datatypes）。
///
/// P0 修复（2026-06-17 审计）：
///   - 新增 semantic_tag_ 字段区分 dB/deg/Np/无量纲。
///   - Unit::decibels() != Unit::degrees() != Unit::dimensionless()。
///   - 8 字节对齐（6×int8 + scale int8 + tag uint8 = 8 bytes）。
///
/// 设计模式：Value Object（不可变值对象）

#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

#include "openocean/base/result.hpp"

namespace openocean {
namespace core {

/// @brief 语义标签：区分量纲相同但语义不同的单位。
enum class UnitSemantic : std::uint8_t {
    kNone = 0,     ///< 无特殊语义
    kDecibel = 1,  ///< 分贝（无量纲，但对数尺度）
    kDegree = 2,   ///< 角度（无量纲，但几何意义）
    kNeper = 3,    ///< 奈培（无量纲，对数衰减）
};

/// @brief 物理单位——SI 量纲 + 缩放因子 + 语义标签。
class Unit {
public:
    constexpr Unit() noexcept = default;

    // ---- SI 基本单位 ----
    [[nodiscard]] static constexpr Unit dimensionless() noexcept { return Unit{}; }
    [[nodiscard]] static constexpr Unit meters() noexcept {
        Unit u;
        u.meter_ = 1;
        return u;
    }
    [[nodiscard]] static constexpr Unit seconds() noexcept {
        Unit u;
        u.second_ = 1;
        return u;
    }
    [[nodiscard]] static constexpr Unit kilograms() noexcept {
        Unit u;
        u.kg_ = 1;
        return u;
    }
    [[nodiscard]] static constexpr Unit amperes() noexcept {
        Unit u;
        u.ampere_ = 1;
        return u;
    }
    [[nodiscard]] static constexpr Unit kelvin() noexcept {
        Unit u;
        u.kelvin_ = 1;
        return u;
    }

    // ---- 海洋声学常用单位 ----
    [[nodiscard]] static Unit meters_per_second() noexcept;
    [[nodiscard]] static Unit hertz() noexcept;
    [[nodiscard]] static Unit kilohertz() noexcept;
    [[nodiscard]] static Unit pascals() noexcept;
    [[nodiscard]] static Unit micropascals() noexcept;
    /// @brief 分贝（语义标签 ≠ 无量纲）。
    [[nodiscard]] static Unit decibels() noexcept;
    /// @brief 角度（语义标签 ≠ 无量纲）。
    [[nodiscard]] static Unit degrees() noexcept;
    [[nodiscard]] static Unit meters_per_second_squared() noexcept;
    [[nodiscard]] static Unit kg_per_cubic_meter() noexcept;
    [[nodiscard]] static Unit watts_per_square_meter() noexcept;
    /// @brief 奈培/米（衰减系数，语义标签 ≠ 无量纲）。
    [[nodiscard]] static Unit nepers_per_meter() noexcept;

    // ---- 自定义 ----
    [[nodiscard]] static constexpr Unit custom(
        int m, int kg, int s, int a, int k, int scale_factor = 0,
        UnitSemantic semantic = UnitSemantic::kNone) noexcept {
        Unit u;
        u.meter_ = static_cast<std::int8_t>(m);
        u.kg_ = static_cast<std::int8_t>(kg);
        u.second_ = static_cast<std::int8_t>(s);
        u.ampere_ = static_cast<std::int8_t>(a);
        u.kelvin_ = static_cast<std::int8_t>(k);
        u.scale_factor_ = static_cast<std::int8_t>(scale_factor);
        u.semantic_ = semantic;
        return u;
    }

    // ---- 查询 ----
    [[nodiscard]] constexpr int meter_exp() const noexcept { return meter_; }
    [[nodiscard]] constexpr int kg_exp() const noexcept { return kg_; }
    [[nodiscard]] constexpr int second_exp() const noexcept { return second_; }
    [[nodiscard]] constexpr int ampere_exp() const noexcept { return ampere_; }
    [[nodiscard]] constexpr int kelvin_exp() const noexcept { return kelvin_; }
    [[nodiscard]] constexpr int scale_factor() const noexcept { return scale_factor_; }
    [[nodiscard]] constexpr UnitSemantic semantic() const noexcept { return semantic_; }
    [[nodiscard]] constexpr bool is_dimensionless() const noexcept {
        return meter_ == 0 && kg_ == 0 && second_ == 0 && ampere_ == 0 && kelvin_ == 0;
    }

    // ---- 哈希 ----
    [[nodiscard]] std::size_t hash() const noexcept;

    // ---- 比较（P0 修复：比较 semantic_ 标签） ----
    [[nodiscard]] bool operator==(const Unit& rhs) const noexcept {
        return meter_ == rhs.meter_ && kg_ == rhs.kg_ && second_ == rhs.second_ &&
               ampere_ == rhs.ampere_ && kelvin_ == rhs.kelvin_ &&
               scale_factor_ == rhs.scale_factor_ && semantic_ == rhs.semantic_;
    }
    [[nodiscard]] bool operator!=(const Unit& rhs) const noexcept { return !(*this == rhs); }

    // ---- 复合运算（语义标签不传播） ----
    [[nodiscard]] Unit operator*(const Unit& rhs) const noexcept;
    [[nodiscard]] Unit operator/(const Unit& rhs) const noexcept;

    // ---- 转换 ----
    [[nodiscard]] double conversion_factor_to(const Unit& target) const noexcept;

    // ---- 序列化 ----
    [[nodiscard]] nlohmann::json to_json_object() const;
    [[nodiscard]] static Result<Unit> from_json_object(const nlohmann::json& value);
    [[nodiscard]] std::string to_string() const;
    [[nodiscard]] static Unit from_string(std::string_view str) noexcept;

private:
    std::int8_t meter_ = 0, kg_ = 0, second_ = 0, ampere_ = 0, kelvin_ = 0;
    std::int8_t scale_factor_ = 0;
    UnitSemantic semantic_ = UnitSemantic::kNone;
};

}  // namespace core
}  // namespace openocean
