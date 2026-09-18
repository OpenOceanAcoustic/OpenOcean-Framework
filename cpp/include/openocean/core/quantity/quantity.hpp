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
#include "openocean/io/json.hpp"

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
    [[nodiscard]] nlohmann::json to_json_object() const {
        if (!std::isfinite(value_)) throw std::invalid_argument("Quantity must be finite");
        return nlohmann::json{{"value", value_}, {"unit", unit_.to_json_object()}};
    }
    [[nodiscard]] std::string to_json() const { return to_json_object().dump(); }
    [[nodiscard]] static Result<BasicQuantity> from_json_object(const nlohmann::json& json) try {
        if (!json.is_object() || json.size() != 2 || !json.at("value").is_number())
            throw std::invalid_argument("Quantity requires exactly value and unit");
        const auto value = json.at("value").template get<double>();
        if (!std::isfinite(value)) throw std::invalid_argument("Quantity must be finite");
        auto unit = Unit::from_json_object(json.at("unit"));
        if (!unit.ok()) return Result<BasicQuantity>::Error(unit.status());
        return Result<BasicQuantity>::Ok(BasicQuantity{value, std::move(unit).value()});
    } catch (const std::exception& e) {
        return Result<BasicQuantity>::Error(ErrorCode::kParseError, e.what());
    }
    [[nodiscard]] static Result<BasicQuantity> parse_json(std::string_view bytes) {
        auto json = io::parse_json(bytes);
        if (!json.ok()) return Result<BasicQuantity>::Error(json.status());
        return from_json_object(json.value());
    }
    [[nodiscard]] static BasicQuantity from_json(std::string_view bytes) {
        auto parsed = parse_json(bytes);
        if (!parsed.ok()) throw std::invalid_argument(parsed.status().message());
        return std::move(parsed).value();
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
