#include "openocean/core/spatial/geo_point.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace openocean::core;

TEST_CASE("Coordinate: factory values preserve frame identity", "[core][spatial]") {
    auto wgs84 = Coordinate::wgs84();
    auto utm_north = Coordinate::utm(50, true);
    auto utm_south = Coordinate::utm(50, false);
    auto cart = Coordinate::cartesian("tank");

    REQUIRE(wgs84.type() == CoordinateFrameType::kWGS84);
    REQUIRE(utm_north.type() == CoordinateFrameType::kUTM);
    REQUIRE(cart.type() == CoordinateFrameType::kCartesian);
    REQUIRE(utm_north.utm_zone() == 50);
    REQUIRE(utm_north.utm_north());
    REQUIRE_FALSE(utm_south.utm_north());
    REQUIRE(cart.utm_zone() == 0);
    REQUIRE(cart.utm_north());

    REQUIRE(wgs84.to_string() == "WGS84");
    REQUIRE(utm_north.to_string() == "UTM Zone 50N");
    REQUIRE(utm_south.to_string() == "UTM Zone 50S");
    REQUIRE(cart.to_string() == "Cartesian:tank");
    REQUIRE(Coordinate::cartesian().to_string() == "Cartesian");
}

TEST_CASE("Coordinate: equality distinguishes coordinate implementations",
          "[core][spatial]") {
    REQUIRE(Coordinate::wgs84() == Coordinate::from_json("{\"type\":\"WGS84\"}"));
    REQUIRE(Coordinate::utm(50, true) == Coordinate::from_json("{\"type\":\"UTM Zone 50N\"}"));
    REQUIRE(Coordinate::cartesian() == Coordinate::from_json("{}"));
    REQUIRE(Coordinate::utm(50, true) != Coordinate::utm(51, true));
    REQUIRE(Coordinate::utm(50, true) != Coordinate::utm(50, false));
    REQUIRE(Coordinate::cartesian("a") != Coordinate::cartesian("b"));
}

TEST_CASE("GeoPoint: geo and xyz accessors expose stable component order",
          "[core][spatial]") {
    auto geo = GeoPoint::geo(22.1, 113.2, 45.0);
    auto xyz = GeoPoint::xyz(1.0, 2.0, 3.0, Coordinate::cartesian("local"));

    REQUIRE(geo.latitude() == Catch::Approx(22.1));
    REQUIRE(geo.longitude() == Catch::Approx(113.2));
    REQUIRE(geo.depth() == Catch::Approx(45.0));
    REQUIRE(geo[0] == Catch::Approx(22.1));
    REQUIRE(geo[1] == Catch::Approx(113.2));
    REQUIRE(geo[2] == Catch::Approx(45.0));
    REQUIRE(std::isnan(geo[3]));

    REQUIRE(xyz.x() == Catch::Approx(1.0));
    REQUIRE(xyz.y() == Catch::Approx(2.0));
    REQUIRE(xyz.z() == Catch::Approx(3.0));
    REQUIRE(xyz.coordinate().type() == CoordinateFrameType::kCartesian);
    REQUIRE(xyz != geo);
}

TEST_CASE("GeoPoint: JSON round-trip and malformed JSON are defensive",
          "[core][spatial][defensive]") {
    auto point = GeoPoint::geo(1.25, 2.5, 3.75);
    auto parsed = GeoPoint::from_json(point.to_json());

    REQUIRE(parsed == point);
    REQUIRE(GeoPoint::from_json("{}") == GeoPoint{});
    REQUIRE(GeoPoint::from_json("{\"lat\":bad,\"lon\":2,\"depth\":3}") == GeoPoint{});
}

TEST_CASE("Coordinate names identify real immutable frames", "[core][spatial]") {
    REQUIRE(Coordinate{}.name() == "WGS84");
    REQUIRE(Coordinate::utm(31, false).name() == "UTM Zone 31S");
    REQUIRE(Coordinate::cartesian().name() == "Cartesian");
    auto custom = Coordinate::cartesian("tank-local");
    const auto copied = custom;
    custom = Coordinate::wgs84();
    REQUIRE(copied.name() == "tank-local");
    REQUIRE_THROWS_AS(Coordinate(nullptr), std::invalid_argument);
}
