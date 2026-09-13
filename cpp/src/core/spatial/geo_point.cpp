/// @file geo_point.cpp — Coordinate + GeoPoint 实现（M01）。
#include "openocean/core/spatial/geo_point.hpp"

#include <sstream>
#include <stdexcept>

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
std::string Coordinate::to_json() const {
    std::ostringstream oss;
    oss << "{\"type\":\"" << impl_->to_string() << "\"}";
    return oss.str();
}
Coordinate Coordinate::from_json(std::string_view json) {
    if (json.find("WGS84") != std::string_view::npos) return wgs84();
    if (json.find("UTM") != std::string_view::npos) return utm(50, true);
    return cartesian();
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
std::string GeoPoint::to_json() const {
    std::ostringstream oss;
    oss << "{\"lat\":" << values_[0] << ",\"lon\":" << values_[1] << ",\"depth\":" << values_[2]
        << ",\"coordinate\":" << coord_.to_json() << "}";
    return oss.str();
}
GeoPoint GeoPoint::from_json(std::string_view json) {
    auto lp = json.find("\"lat\":");
    if (lp == std::string_view::npos) return {};
    try {
        return geo(std::stod(std::string(json.substr(lp + 6))),
                   std::stod(std::string(json.substr(json.find("\"lon\":") + 6))),
                   std::stod(std::string(json.substr(json.find("\"depth\":") + 8))));
    } catch (...) {
        return {};
    }
}

}  // namespace core
}  // namespace openocean
