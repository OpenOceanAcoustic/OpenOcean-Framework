#include "openocean/core/unit/unit.hpp"
#include "openocean/core/unit/unit_registry.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>

using namespace openocean::core;

TEST_CASE("Unit defensive coverage: factory strings and semantic conversions",
          "[core][unit][defensive]") {
    REQUIRE(Unit::from_string("m/s^2") == Unit::meters_per_second_squared());
    REQUIRE(Unit::from_string("kg/m^3") == Unit::kg_per_cubic_meter());
    REQUIRE(Unit::from_string("Np/m") == Unit::nepers_per_meter());
    REQUIRE(Unit::from_string("kg") == Unit::kilograms());
    REQUIRE(Unit::from_string("unknown") == Unit::dimensionless());

    REQUIRE(Unit::pascals().to_string() == "Pa");
    REQUIRE(Unit::micropascals().to_string() == "uPa");
    REQUIRE(Unit::meters_per_second_squared().to_string().find("s^-2") != std::string::npos);
    REQUIRE(Unit::watts_per_square_meter().to_string().find("kg^1") != std::string::npos);

    const auto meter_second = Unit::meters() * Unit::seconds();
    REQUIRE(meter_second.meter_exp() == 1);
    REQUIRE(meter_second.second_exp() == 1);
    REQUIRE((Unit::meters() / Unit::seconds()).second_exp() == -1);
    REQUIRE(Unit::hertz().conversion_factor_to(Unit::kilohertz()) == Catch::Approx(0.001));
    REQUIRE(std::isnan(Unit::meters().conversion_factor_to(Unit::seconds())));
    REQUIRE(std::isnan(Unit::degrees().conversion_factor_to(Unit::dimensionless())));
}

TEST_CASE("UnitRegistry defensive coverage: SI, custom registrations, unknown reverse lookup",
          "[core][unit][registry]") {
    const auto& si = UnitRegistry::si();
    REQUIRE(si.from_string("m").ok());
    REQUIRE(si.from_string("A").value() == Unit::amperes());
    REQUIRE(si.to_string(Unit::kelvin()) == "K");
    REQUIRE(si.to_string(Unit::custom(2, 0, 0, 0, 0)) == "(unknown)");

    UnitRegistry registry;
    registry.register_unit("custom-speed", Unit::meters_per_second());
    REQUIRE(registry.from_string("custom-speed").ok());
    REQUIRE(registry.to_string(Unit::meters_per_second()) == "custom-speed");
}

TEST_CASE("Unit decimal scales preserve negative exponents", "[core][unit][defensive]") {
    const auto scaled = Unit::custom(2, 0, -3, 0, 0, -6);
    REQUIRE(scaled.to_string().find("10^-6*") == 0);
    REQUIRE(scaled.to_string().find("s^-3") != std::string::npos);
}
