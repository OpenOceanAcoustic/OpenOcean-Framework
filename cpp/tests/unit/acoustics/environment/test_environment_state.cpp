/// @file test_environment_state.cpp — EnvironmentState + NoiseField 全覆盖测试。
#include "openocean/acoustics/environment/environment_state.hpp"
#include "openocean/acoustics/environment/noise_field.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
using namespace openocean::acoustics;

TEST_CASE("EnvironmentState: 默认空", "[acoustics][environment]") {
    EnvironmentState e; REQUIRE(e.empty());
    e.wind_speed_mps = 5.0; REQUIRE(e.wind_speed_mps == Catch::Approx(5.0));
}
TEST_CASE("EnvironmentState: 2D/3D 维度", "[acoustics][environment]") {
    EnvironmentState e; REQUIRE(e.dimension == EnvironmentDimension::k2D);
    e.dimension = EnvironmentDimension::k3D; REQUIRE(e.dimension == EnvironmentDimension::k3D);
}
TEST_CASE("EnvironmentState: equality", "[acoustics][environment]") {
    EnvironmentState a, b; REQUIRE(a == b);
    a.wind_speed_mps = 10.0; REQUIRE(a != b);
}
TEST_CASE("EnvironmentState: JSON round-trip", "[acoustics][environment]") {
    EnvironmentState e; e.wind_speed_mps = 7.0; e.dimension = EnvironmentDimension::k2p5D;
    e.sea_surface_roughness_m = 0.5; e.data_source = "offline.nc";
    auto j = e.to_json(); REQUIRE(j.find("7") != std::string::npos); REQUIRE(j.find("1") != std::string::npos);
    auto parsed = EnvironmentState::from_json(j);
    REQUIRE(parsed == e);
}

TEST_CASE("NoiseField: 默认空", "[acoustics][noise]") {
    NoiseField nf; REQUIRE(nf.empty());
    nf.add_component(NoiseComponent{});
    REQUIRE_FALSE(nf.empty()); REQUIRE(nf.component_count() == 1);
}
TEST_CASE("NoiseField: JSON", "[acoustics][noise]") {
    NoiseField nf; nf.total_level_dB = 60.0;
    nf.center_frequency_hz = 1200.0;
    nf.bandwidth_hz = 100.0;
    NoiseComponent component;
    component.type = NoiseSourceType::kShipping;
    component.level_dB = 55.0;
    component.center_frequency_hz = 1200.0;
    nf.add_component(component);
    auto j = nf.to_json(); REQUIRE(j.find("60") != std::string::npos);
    auto parsed = NoiseField::from_json(j);
    REQUIRE(parsed == nf);
}

TEST_CASE("Environment and Noise invalid JSON return defaults", "[acoustics][environment][noise]") {
    REQUIRE(EnvironmentState::from_json("not json") == EnvironmentState{});
    REQUIRE(NoiseField::from_json("not json") == NoiseField{});
}
