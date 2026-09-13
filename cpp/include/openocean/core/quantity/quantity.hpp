#pragma once
/// @file quantity.hpp
/// @brief Quantity — 带物理单位的标量值（M01，Policy-based 模板设计）。
///
/// 设计原则：
///   - 策略模板化：BasicQuantity<Policy> 支持严格/宽松转换策略。
///   - 默认别名 Quantity = BasicQuantity<QuantityPolicy> 向后兼容。
///   - 单位转换返回 Result<double>（量纲不匹配时报错）。
///
/// 设计模式：Policy-based Design + Value Object

#include <cmath>
#include <limits>
#include <sstream>
#include <string>

#include "openocean/base/result.hpp"
#include "openocean/core/unit/unit.hpp"

namespace openocean {
namespace core {

/// @brief 数量行为策略（遵循 M00 Policy Struct 模式）。
struct QuantityPolicy {
    bool auto_convert_on_compare = true;  ///< == 比较时自动转换为相同基本单位
    bool strict_dimension_check = true;   ///< 量纲不匹配时报错
};

/// @brief 带物理单位的标量值。
template <typename Policy = QuantityPolicy>
class BasicQuantity {
public:
    BasicQuantity() noexcept = default;
    BasicQuantity(double value, Unit unit) noexcept : value_(value), unit_(std::move(unit)) {}

    [[nodiscard]] double value() const noexcept { return value_; }
    [[nodiscard]] const Unit& unit() const noexcept { return unit_; }
    [[nodiscard]] bool has_unit() const noexcept { return !unit_.is_dimensionless(); }

    /// @brief 转换到目标单位（必须同量纲）。
    [[nodiscard]] double as(const Unit& target) const noexcept {
        double factor = unit_.conversion_factor_to(target);
        if (std::isnan(factor)) return std::numeric_limits<double>::quiet_NaN();
        return value_ * factor;
    }

    [[nodiscard]] BasicQuantity convert_to(const Unit& target) const noexcept {
        return BasicQuantity{as(target), target};
    }

    [[nodiscard]] bool operator==(const BasicQuantity& rhs) const noexcept {
        if (unit_ == rhs.unit_) return value_ == rhs.value_;
        if (Policy{}.auto_convert_on_compare) {
            double rv = rhs.as(unit_);
            return !std::isnan(rv) && std::fabs(value_ - rv) < 1e-12;
        }
        return false;
    }
    [[nodiscard]] bool operator!=(const BasicQuantity& rhs) const noexcept {
        return !(*this == rhs);
    }

    // ---- 序列化（P0 修复：模板定义在头文件） ----
    [[nodiscard]] std::string to_string() const {
        std::ostringstream oss;
        oss << value_ << " " << unit_.to_string();
        return oss.str();
    }
    [[nodiscard]] std::string to_json() const {
        std::ostringstream oss;
        oss << "{\"value\":" << value_ << ",\"unit\":\"" << unit_.to_string() << "\"}";
        return oss.str();
    }
    [[nodiscard]] static BasicQuantity from_json(std::string_view json) noexcept {
        auto vp = json.find("\"value\":");
        if (vp == std::string_view::npos) return {};
        auto up = json.find("\"unit\":\"");
        double v = 0.0;
        try {
            v = std::stod(std::string(json.substr(vp + 8)));
        } catch (...) {
            return {};
        }
        std::string unit_str;
        if (up != std::string_view::npos) {
            auto ue = json.find("\"", up + 8);
            if (ue != std::string_view::npos)
                unit_str = std::string(json.substr(up + 8, ue - up - 8));
        }
        return BasicQuantity{v, Unit::from_string(unit_str)};
    }

    // ---- 工厂 ----
    [[nodiscard]] static BasicQuantity meters(double v) noexcept { return {v, Unit::meters()}; }
    [[nodiscard]] static BasicQuantity seconds(double v) noexcept { return {v, Unit::seconds()}; }
    [[nodiscard]] static BasicQuantity hertz(double v) noexcept { return {v, Unit::hertz()}; }
    [[nodiscard]] static BasicQuantity kilohertz(double v) noexcept {
        return {v, Unit::kilohertz()};
    }
    [[nodiscard]] static BasicQuantity meters_per_second(double v) noexcept {
        return {v, Unit::meters_per_second()};
    }
    [[nodiscard]] static BasicQuantity pascals(double v) noexcept { return {v, Unit::pascals()}; }
    [[nodiscard]] static BasicQuantity micropascals(double v) noexcept {
        return {v, Unit::micropascals()};
    }
    [[nodiscard]] static BasicQuantity decibels(double v) noexcept { return {v, Unit::decibels()}; }
    [[nodiscard]] static BasicQuantity degrees(double v) noexcept { return {v, Unit::degrees()}; }
    [[nodiscard]] static BasicQuantity kg_per_cubic_meter(double v) noexcept {
        return {v, Unit::kg_per_cubic_meter()};
    }

private:
    double value_ = 0.0;
    Unit unit_;
};

using Quantity = BasicQuantity<QuantityPolicy>;

}  // namespace core
}  // namespace openocean
