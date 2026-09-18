/// @file geo_point.cpp — Coordinate + GeoPoint 实现（M01）。
#include "openocean/core/spatial/geo_point.hpp"

#include <charconv>
#include <sstream>
#include <stdexcept>

#include "openocean/io/json.hpp"

namespace openocean {
namespace core {

// --- CoordinateBase 具体实现 ---
namespace {
struct WGS84Impl final : CoordinateBase {
    CoordinateFrameType type() const noexcept override { return CoordinateFrameType::kWGS84; }
    std::string name() const noexcept override { return "WGS84"; }
    std::string to_string() const override { return "WGS84"; }
    std::unique_ptr<CoordinateBase> clone() const override { return std::make_unique<WGS84Impl>(); }
    bool equals(const CoordinateBase& o) const noexcept override {
        return o.type() == CoordinateFrameType::kWGS84;
    }
};

struct UTMImpl final : CoordinateBase {
    int zone;
    bool north;
    UTMImpl(int z, bool n) : zone(z), north(n) {}
    CoordinateFrameType type() const noexcept override { return CoordinateFrameType::kUTM; }
    std::string name() const noexcept override { return to_string(); }
    std::string to_string() const override {
        std::ostringstream oss;
        oss << "UTM Zone " << zone << (north ? "N" : "S");
        return oss.str();
    }
    std::unique_ptr<CoordinateBase> clone() const override {
        return std::make_unique<UTMImpl>(zone, north);
    }
    bool equals(const CoordinateBase& o) const noexcept override {
        auto* u = dynamic_cast<const UTMImpl*>(&o);
        return u && u->zone == zone && u->north == north;
    }
};

struct CartesianImpl final : CoordinateBase {
    std::string nm;
    explicit CartesianImpl(std::string n) : nm(std::move(n)) {}
    CoordinateFrameType type() const noexcept override { return CoordinateFrameType::kCartesian; }
    std::string name() const noexcept override { return nm.empty() ? "Cartesian" : nm; }
    std::string to_string() const override { return "Cartesian" + (nm.empty() ? "" : ":" + nm); }
    std::unique_ptr<CoordinateBase> clone() const override {
        return std::make_unique<CartesianImpl>(nm);
    }
    bool equals(const CoordinateBase& o) const noexcept override {
        auto* c = dynamic_cast<const CartesianImpl*>(&o);
        return c && c->nm == nm;
    }
};
}  // namespace

Coordinate::Coordinate() : Coordinate(std::make_shared<WGS84Impl>()) {}

Coordinate::Coordinate(std::shared_ptr<const CoordinateBase> impl) : impl_(std::move(impl)) {
    if (!impl_) throw std::invalid_argument("Coordinate implementation must not be null");
    name_ = impl_->name();
}

Coordinate Coordinate::wgs84() { return Coordinate(std::make_shared<WGS84Impl>()); }
Coordinate Coordinate::utm(int zone, bool north) {
    if (zone < 1 || zone > 60) throw std::invalid_argument("UTM zone must be 1..60");
    return Coordinate(std::make_shared<UTMImpl>(zone, north));
}
Coordinate Coordinate::cartesian(std::string name) {
    return Coordinate(std::make_shared<CartesianImpl>(std::move(name)));
}

CoordinateFrameType Coordinate::type() const noexcept { return impl_->type(); }
const std::string& Coordinate::name() const noexcept { return name_; }
int Coordinate::utm_zone() const noexcept {
    auto* u = dynamic_cast<const UTMImpl*>(impl_.get());
    return u ? u->zone : 0;
}
bool Coordinate::utm_north() const noexcept {
    auto* u = dynamic_cast<const UTMImpl*>(impl_.get());
    return u ? u->north : true;
}
bool Coordinate::operator==(const Coordinate& rhs) const noexcept {
    return impl_->equals(*rhs.impl_);
}
std::string Coordinate::to_string() const { return impl_->to_string(); }
nlohmann::json Coordinate::to_json_object() const {
    if (type() == CoordinateFrameType::kWGS84) return nlohmann::json{{"type", "WGS84"}};
    if (type() == CoordinateFrameType::kUTM)
        return nlohmann::json{{"type", "UTM"}, {"zone", utm_zone()}, {"north", utm_north()}};
    if (const auto* cart = dynamic_cast<const CartesianImpl*>(impl_.get()))
        return nlohmann::json{{"type", "Cartesian"}, {"name", cart->nm}};
    throw std::invalid_argument("Coordinate implementation has no registered JSON codec");
}
std::string Coordinate::to_json() const { return to_json_object().dump(); }
Result<Coordinate> Coordinate::from_json_object(const nlohmann::json& value) try {
    if (!value.is_object() || !value.at("type").is_string())
        throw std::invalid_argument("Coordinate requires an object and type");
    const auto type = value.at("type").get<std::string>();
    if (type == "WGS84" && value.size() == 1) return Result<Coordinate>::Ok(wgs84());
    if (type == "Cartesian" && value.size() == 1) return Result<Coordinate>::Ok(cartesian());
    if (type == "Cartesian" && value.size() == 2 && value.at("name").is_string())
        return Result<Coordinate>::Ok(cartesian(value.at("name").get<std::string>()));
    if (type == "UTM" && value.size() == 3 && value.at("zone").is_number_integer() &&
        value.at("north").is_boolean()) {
        const auto& zone = value.at("zone");
        if ((zone.is_number_unsigned() && zone.get<std::uint64_t>() > 60) ||
            zone.get<std::int64_t>() < 1 || zone.get<std::int64_t>() > 60)
            throw std::invalid_argument("Invalid UTM zone");
        return Result<Coordinate>::Ok(utm(zone.get<int>(), value.at("north").get<bool>()));
    }
    // Exact legacy labels are an explicit boundary adapter, never substring detection.
    if (value.size() == 1 && type.starts_with("Cartesian:"))
        return Result<Coordinate>::Ok(cartesian(type.substr(10)));
    if (value.size() == 1 && type.starts_with("UTM Zone ") &&
        (type.back() == 'N' || type.back() == 'S')) {
        const auto text = std::string_view(type).substr(9, type.size() - 10);
        int zone = 0;
        auto converted = std::from_chars(text.data(), text.data() + text.size(), zone);
        if (converted.ec == std::errc{} && converted.ptr == text.data() + text.size())
            return Result<Coordinate>::Ok(utm(zone, type.back() == 'N'));
    }
    throw std::invalid_argument("Unknown or malformed Coordinate representation");
} catch (const std::exception& e) {
    return Result<Coordinate>::Error(ErrorCode::kParseError, e.what());
}
Result<Coordinate> Coordinate::parse_json(std::string_view bytes) {
    auto value = io::parse_json(bytes);
    if (!value.ok()) return Result<Coordinate>::Error(value.status());
    return from_json_object(value.value());
}
Coordinate Coordinate::from_json(std::string_view bytes) {
    auto value = parse_json(bytes);
    if (!value.ok()) throw std::invalid_argument(value.status().message());
    return std::move(value).value();
}

// --- GeoPoint ---
GeoPoint GeoPoint::geo(double lat, double lon, double depth) {
    GeoPoint p;
    p.values_[0] = lat;
    p.values_[1] = lon;
    p.values_[2] = depth;
    return p;
}
GeoPoint GeoPoint::xyz(double x, double y, double z, Coordinate coord) {
    GeoPoint p;
    p.coord_ = std::move(coord);
    p.values_[0] = x;
    p.values_[1] = y;
    p.values_[2] = z;
    return p;
}
bool GeoPoint::operator==(const GeoPoint& rhs) const noexcept {
    return coord_ == rhs.coord_ && values_[0] == rhs.values_[0] && values_[1] == rhs.values_[1] &&
           values_[2] == rhs.values_[2];
}
nlohmann::json GeoPoint::to_json_object() const {
    for (auto value : values_)
        if (!std::isfinite(value))
            throw std::invalid_argument("GeoPoint components must be finite");
    return nlohmann::json{{"lat", values_[0]},
                          {"lon", values_[1]},
                          {"depth", values_[2]},
                          {"coordinate", coord_.to_json_object()}};
}
std::string GeoPoint::to_json() const { return to_json_object().dump(); }
Result<GeoPoint> GeoPoint::from_json_object(const nlohmann::json& value) try {
    if (!value.is_object() || value.size() != 4)
        throw std::invalid_argument("GeoPoint requires lat, lon, depth and coordinate");
    auto coordinate = Coordinate::from_json_object(value.at("coordinate"));
    if (!coordinate.ok()) return Result<GeoPoint>::Error(coordinate.status());
    double components[3];
    std::size_t i = 0;
    for (const auto* key : {"lat", "lon", "depth"}) {
        if (!value.at(key).is_number())
            throw std::invalid_argument("GeoPoint components must be numeric");
        components[i] = value.at(key).get<double>();
        if (!std::isfinite(components[i++]))
            throw std::invalid_argument("GeoPoint components must be finite");
    }
    if (coordinate.value().type() == CoordinateFrameType::kWGS84 &&
        (components[0] < -90 || components[0] > 90 || components[1] < -180 || components[1] > 180))
        throw std::invalid_argument("WGS84 coordinate out of range");
    return Result<GeoPoint>::Ok(
        xyz(components[0], components[1], components[2], std::move(coordinate).value()));
} catch (const std::exception& e) {
    return Result<GeoPoint>::Error(ErrorCode::kParseError, e.what());
}
Result<GeoPoint> GeoPoint::parse_json(std::string_view bytes) {
    auto value = io::parse_json(bytes);
    if (!value.ok()) return Result<GeoPoint>::Error(value.status());
    return from_json_object(value.value());
}
GeoPoint GeoPoint::from_json(std::string_view bytes) {
    auto value = parse_json(bytes);
    if (!value.ok()) throw std::invalid_argument(value.status().message());
    return std::move(value).value();
}

}  // namespace core
}  // namespace openocean
