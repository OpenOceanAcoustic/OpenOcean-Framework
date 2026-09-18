/// @file unit.cpp — Unit + UnitRegistry 实现（M01，P0 修复）。
#include "openocean/core/unit/unit.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <mutex>
#include <sstream>

#include "openocean/base/result.hpp"
#include "openocean/core/unit/unit_registry.hpp"

namespace openocean {
namespace core {

// ---- 工厂（带语义标签的 P0 修复） ----
Unit Unit::meters_per_second() noexcept { return custom(1, 0, -1, 0, 0); }
Unit Unit::hertz() noexcept { return custom(0, 0, -1, 0, 0); }
Unit Unit::kilohertz() noexcept { return custom(0, 0, -1, 0, 0, 3); }
Unit Unit::pascals() noexcept { return custom(-1, 1, -2, 0, 0); }
Unit Unit::micropascals() noexcept { return custom(-1, 1, -2, 0, 0, -6); }
Unit Unit::decibels() noexcept { return custom(0, 0, 0, 0, 0, 0, UnitSemantic::kDecibel); }
Unit Unit::degrees() noexcept { return custom(0, 0, 0, 0, 0, 0, UnitSemantic::kDegree); }
Unit Unit::meters_per_second_squared() noexcept { return custom(1, 0, -2, 0, 0); }
Unit Unit::kg_per_cubic_meter() noexcept { return custom(-3, 1, 0, 0, 0); }
Unit Unit::watts_per_square_meter() noexcept { return custom(0, 1, -3, 0, 0); }
Unit Unit::nepers_per_meter() noexcept { return custom(-1, 0, 0, 0, 0, 0, UnitSemantic::kNeper); }

std::size_t Unit::hash() const noexcept {
    std::size_t h = 0;
    auto mix = [&h](std::int8_t v) {
        h ^= static_cast<std::size_t>(static_cast<unsigned char>(v)) + 0x9e3779b9 + (h << 6) +
             (h >> 2);
    };
    mix(meter_);
    mix(kg_);
    mix(second_);
    mix(ampere_);
    mix(kelvin_);
    mix(scale_factor_);
    mix(static_cast<std::int8_t>(semantic_));
    return h;
}

Unit Unit::operator*(const Unit& rhs) const noexcept {
    return custom(static_cast<int>(meter_) + static_cast<int>(rhs.meter_),
                  static_cast<int>(kg_) + static_cast<int>(rhs.kg_),
                  static_cast<int>(second_) + static_cast<int>(rhs.second_),
                  static_cast<int>(ampere_) + static_cast<int>(rhs.ampere_),
                  static_cast<int>(kelvin_) + static_cast<int>(rhs.kelvin_),
                  static_cast<int>(scale_factor_) + static_cast<int>(rhs.scale_factor_));
}

Unit Unit::operator/(const Unit& rhs) const noexcept {
    return custom(static_cast<int>(meter_) - static_cast<int>(rhs.meter_),
                  static_cast<int>(kg_) - static_cast<int>(rhs.kg_),
                  static_cast<int>(second_) - static_cast<int>(rhs.second_),
                  static_cast<int>(ampere_) - static_cast<int>(rhs.ampere_),
                  static_cast<int>(kelvin_) - static_cast<int>(rhs.kelvin_),
                  static_cast<int>(scale_factor_) - static_cast<int>(rhs.scale_factor_));
}

double Unit::conversion_factor_to(const Unit& target) const noexcept {
    // 语义标签不同 → 不可转换
    if (semantic_ != target.semantic_) return std::numeric_limits<double>::quiet_NaN();
    if (meter_ != target.meter_ || kg_ != target.kg_ || second_ != target.second_ ||
        ampere_ != target.ampere_ || kelvin_ != target.kelvin_)
        return std::numeric_limits<double>::quiet_NaN();
    return std::pow(10.0, static_cast<double>(static_cast<int>(scale_factor_) -
                                              static_cast<int>(target.scale_factor_)));
}

std::string Unit::to_string() const {
    if (*this == meters_per_second()) return "m/s";
    if (*this == hertz()) return "Hz";
    if (*this == kilohertz()) return "kHz";
    if (*this == pascals()) return "Pa";
    if (*this == micropascals()) return "uPa";
    if (*this == decibels()) return "dB";
    if (*this == degrees()) return "deg";
    if (*this == meters()) return "m";
    if (*this == seconds()) return "s";
    if (*this == nepers_per_meter()) return "Np/m";
    if (*this == dimensionless()) return "(dimensionless)";
    std::ostringstream oss;
    if (scale_factor_ != 0) {
        std::array<char, 5> exponent{};
        const auto converted =
            std::to_chars(exponent.data(), exponent.data() + exponent.size(), scale_factor_);
        if (converted.ec != std::errc{})
            throw std::runtime_error("Unit exponent formatting failed");
        oss << "10^"
            << std::string_view(exponent.data(),
                                static_cast<std::size_t>(converted.ptr - exponent.data()))
            << "*";
    }
    if (meter_ != 0) oss << "m^" << static_cast<int>(meter_);
    if (kg_ != 0) oss << "kg^" << static_cast<int>(kg_);
    if (second_ != 0) oss << "s^" << static_cast<int>(second_);
    return oss.str();
}

Unit Unit::from_string(std::string_view str) noexcept {
    if (str == "m/s") return meters_per_second();
    if (str == "Hz") return hertz();
    if (str == "kHz") return kilohertz();
    if (str == "Pa") return pascals();
    if (str == "uPa") return micropascals();
    if (str == "dB") return decibels();
    if (str == "deg") return degrees();
    if (str == "m/s^2") return meters_per_second_squared();
    if (str == "kg/m^3") return kg_per_cubic_meter();
    if (str == "Np/m") return nepers_per_meter();
    if (str == "m") return meters();
    if (str == "s") return seconds();
    if (str == "kg") return kilograms();
    return dimensionless();
}

nlohmann::json Unit::to_json_object() const {
    const auto text = to_string();
    if ((text == "(dimensionless)" || text == "m" || text == "s" || text == "m/s" || text == "Hz" ||
         text == "kHz" || text == "Pa" || text == "uPa" || text == "dB" || text == "deg" ||
         text == "Np/m") &&
        from_string(text) == *this)
        return text;
    return nlohmann::json{
        {"exponents", {meter_exp(), kg_exp(), second_exp(), ampere_exp(), kelvin_exp()}},
        {"scale", scale_factor()},
        {"semantic", static_cast<unsigned>(semantic())}};
}
Result<Unit> Unit::from_json_object(const nlohmann::json& value) try {
    if (value.is_string()) {
        const auto text = value.get<std::string>();
        const std::array<std::string_view, 17> names{
            "",      "(dimensionless)", "m/s",  "Hz", "kHz", "Pa", "uPa", "dB", "deg",
            "m/s^2", "kg/m^3",          "Np/m", "m",  "s",   "kg", "A",   "K"};
        if (std::find(names.begin(), names.end(), text) == names.end())
            throw std::invalid_argument("Unknown unit");
        if (text == "A") return Result<Unit>::Ok(amperes());
        if (text == "K") return Result<Unit>::Ok(kelvin());
        return Result<Unit>::Ok(from_string(text));
    }
    if (!value.is_object() || value.size() != 3 || !value.at("exponents").is_array() ||
        value.at("exponents").size() != 5)
        throw std::invalid_argument("Invalid structured unit");
    auto integer = [](const nlohmann::json& number, int low, int high) {
        if (!number.is_number_integer() || number.is_boolean() ||
            (number.is_number_unsigned() &&
             number.get<std::uint64_t>() > static_cast<std::uint64_t>(high)))
            throw std::invalid_argument("Unit exponent must be a bounded integer");
        auto n = number.get<std::int64_t>();
        if (n < low || n > high) throw std::invalid_argument("Unit exponent out of range");
        return static_cast<int>(n);
    };
    const auto& e = value.at("exponents");
    return Result<Unit>::Ok(custom(integer(e[0], -128, 127), integer(e[1], -128, 127),
                                   integer(e[2], -128, 127), integer(e[3], -128, 127),
                                   integer(e[4], -128, 127), integer(value.at("scale"), -128, 127),
                                   static_cast<UnitSemantic>(integer(value.at("semantic"), 0, 3))));
} catch (const std::exception& e) {
    return Result<Unit>::Error(ErrorCode::kParseError, e.what());
}

// ---- UnitRegistry ----
void UnitRegistry::register_unit(std::string_view name, Unit unit, std::string_view /*symbol*/) {
    std::lock_guard<std::mutex> lock(mutex_);
    name_to_unit_[std::string(name)] = unit;
    unit_to_name_[unit] = name;
}

Result<Unit> UnitRegistry::from_string(std::string_view name) const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = name_to_unit_.find(name);
    if (it != name_to_unit_.end()) return Result<Unit>::Ok(it->second);
    return Result<Unit>::Error(ErrorCode::kInvalidArgument,
                               std::string("Unknown unit: ") + std::string(name));
}

std::string UnitRegistry::to_string(const Unit& unit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = unit_to_name_.find(unit);
    return (it != unit_to_name_.end()) ? it->second : "(unknown)";
}

const UnitRegistry& UnitRegistry::si() {
    static UnitRegistry si_reg;
    static std::once_flag initialized;
    std::call_once(initialized, [] {
        si_reg.register_unit("m", Unit::meters());
        si_reg.register_unit("s", Unit::seconds());
        si_reg.register_unit("kg", Unit::kilograms());
        si_reg.register_unit("A", Unit::amperes());
        si_reg.register_unit("K", Unit::kelvin());
    });
    return si_reg;
}

const UnitRegistry& UnitRegistry::common() {
    static UnitRegistry common;
    static std::once_flag initialized;
    std::call_once(initialized, [] {
        common.register_unit("m/s", Unit::meters_per_second());
        common.register_unit("Hz", Unit::hertz());
        common.register_unit("kHz", Unit::kilohertz());
        common.register_unit("Pa", Unit::pascals());
        common.register_unit("uPa", Unit::micropascals());
        common.register_unit("dB", Unit::decibels());
        common.register_unit("deg", Unit::degrees());
        common.register_unit("m/s^2", Unit::meters_per_second_squared());
        common.register_unit("kg/m^3", Unit::kg_per_cubic_meter());
        common.register_unit("W/m^2", Unit::watts_per_square_meter());
        common.register_unit("Np/m", Unit::nepers_per_meter());
    });
    return common;
}

}  // namespace core
}  // namespace openocean
