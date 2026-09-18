#pragma once
/// @file geo_point.hpp
/// @brief Coordinate + GeoPoint — 空间参考系与地理点（M01，Strategy 模式）。
///
/// 设计原则：
///   - Coordinate：值语义的类型擦除（std::shared_ptr<const CoordinateBase>）。
///   - GeoPoint：3 分量点（不可变值对象），支持地理/笛卡尔/球坐标。
///   - SpatialPolicy 控制验证行为。
///
/// 设计模式：Strategy (CoordinateBase) + Bridge (type-erased Coordinate) + Value Object

#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

#include "openocean/base/result.hpp"

namespace openocean {
namespace core {

enum class CoordinateFrameType : std::uint8_t {
    kWGS84 = 0,
    kUTM = 1,
    kCartesian = 2,
    kSpherical = 3,
    kCustom = 99
};

/// @brief 坐标参考系抽象基类（Strategy 模式）。
class CoordinateBase {
public:
    virtual ~CoordinateBase() = default;
    [[nodiscard]] virtual CoordinateFrameType type() const noexcept = 0;
    [[nodiscard]] virtual std::string name() const noexcept = 0;
    [[nodiscard]] virtual std::string to_string() const = 0;
    [[nodiscard]] virtual std::unique_ptr<CoordinateBase> clone() const = 0;
    [[nodiscard]] virtual bool equals(const CoordinateBase& other) const noexcept = 0;
};

/// @brief 类型擦除的坐标参考系（值语义，shared_ptr 共享不可变状态）。
class Coordinate {
public:
    Coordinate();
    explicit Coordinate(std::shared_ptr<const CoordinateBase> impl);

    // ---- 工厂 ----
    [[nodiscard]] static Coordinate wgs84();
    [[nodiscard]] static Coordinate utm(int zone, bool north);
    [[nodiscard]] static Coordinate cartesian(std::string name = "");

    // ---- 查询 ----
    [[nodiscard]] CoordinateFrameType type() const noexcept;
    [[nodiscard]] const std::string& name() const noexcept;
    [[nodiscard]] int utm_zone() const noexcept;
    [[nodiscard]] bool utm_north() const noexcept;

    [[nodiscard]] bool operator==(const Coordinate& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const Coordinate& rhs) const noexcept { return !(*this == rhs); }

    [[nodiscard]] std::string to_string() const;
    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] nlohmann::json to_json_object() const;
    [[nodiscard]] static Result<Coordinate> from_json_object(const nlohmann::json& value);
    [[nodiscard]] static Result<Coordinate> parse_json(std::string_view bytes);
    [[nodiscard]] static Coordinate from_json(std::string_view json);

private:
    std::shared_ptr<const CoordinateBase> impl_;
    std::string name_;
};

/// @brief 空间中的一个点（不可变值对象）。
class GeoPoint {
public:
    GeoPoint() = default;

    [[nodiscard]] static GeoPoint geo(double lat, double lon, double depth);
    [[nodiscard]] static GeoPoint xyz(double x, double y, double z,
                                      Coordinate coord = Coordinate::cartesian());

    [[nodiscard]] double latitude() const noexcept { return values_[0]; }
    [[nodiscard]] double longitude() const noexcept { return values_[1]; }
    [[nodiscard]] double depth() const noexcept { return values_[2]; }
    [[nodiscard]] double x() const noexcept { return values_[0]; }
    [[nodiscard]] double y() const noexcept { return values_[1]; }
    [[nodiscard]] double z() const noexcept { return values_[2]; }
    [[nodiscard]] double operator[](std::size_t i) const noexcept {
        return (i < 3) ? values_[i] : std::numeric_limits<double>::quiet_NaN();
    }
    [[nodiscard]] const Coordinate& coordinate() const noexcept { return coord_; }

    [[nodiscard]] bool operator==(const GeoPoint& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const GeoPoint& rhs) const noexcept { return !(*this == rhs); }

    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] nlohmann::json to_json_object() const;
    [[nodiscard]] static Result<GeoPoint> from_json_object(const nlohmann::json& value);
    [[nodiscard]] static Result<GeoPoint> parse_json(std::string_view bytes);
    [[nodiscard]] static GeoPoint from_json(std::string_view json);

private:
    Coordinate coord_ = Coordinate::wgs84();
    double values_[3] = {};
};

}  // namespace core
}  // namespace openocean
