/// @file test_environment_state.cpp — EnvironmentState + NoiseField 全覆盖测试。
#include "openocean/acoustics/environment/environment_state.hpp"
#include "openocean/acoustics/environment/noise_field.hpp"
#include "openocean/acoustics/environment/sound_speed_profile.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <cmath>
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

TEST_CASE("SoundSpeedProfile: sorts valid samples and interpolates defensively",
          "[acoustics][environment]") {
    SoundSpeedProfile profile;

    REQUIRE(profile.empty());
    REQUIRE(std::isnan(profile.min_speed()));
    REQUIRE(std::isnan(profile.max_speed()));
    REQUIRE(std::isnan(profile.min_depth()));
    REQUIRE(std::isnan(profile.max_depth()));
    REQUIRE(std::isnan(profile.interpolate(10.0)));

    profile.add_sample(100.0, 1520.0);
    profile.add_sample(0.0, 1500.0);
    profile.add_sample(50.0, -1.0);

    REQUIRE(profile.size() == 2);
    REQUIRE(profile[0].depth_m == Catch::Approx(0.0));
    REQUIRE(profile[1].depth_m == Catch::Approx(100.0));
    REQUIRE(profile.interpolate(-1.0) == Catch::Approx(1500.0));
    REQUIRE(profile.interpolate(50.0) == Catch::Approx(1510.0));
    REQUIRE(profile.interpolate(200.0) == Catch::Approx(1520.0));
    REQUIRE(profile.min_speed() == Catch::Approx(1500.0));
    REQUIRE(profile.max_speed() == Catch::Approx(1520.0));
    REQUIRE(profile.min_depth() == Catch::Approx(0.0));
    REQUIRE(profile.max_depth() == Catch::Approx(100.0));
}

TEST_CASE("SoundSpeedProfile: from arrays filters invalid speeds and handles bad input",
          "[acoustics][environment][defensive]") {
    SoundSpeedProfile profile;
    double depths[] = {30.0, 10.0, 20.0};
    double speeds[] = {1510.0, 0.0, 1505.0};

    REQUIRE_FALSE(profile.from_arrays(nullptr, speeds, 3));
    REQUIRE_FALSE(profile.from_arrays(depths, nullptr, 3));
    REQUIRE_FALSE(profile.from_arrays(depths, speeds, 0));
    REQUIRE(profile.from_arrays(depths, speeds, 3));

    REQUIRE(profile.size() == 2);
    REQUIRE(profile[0].depth_m == Catch::Approx(20.0));
    REQUIRE(profile[0].speed_mps == Catch::Approx(1505.0));
    REQUIRE(profile[1].depth_m == Catch::Approx(30.0));
}

TEST_CASE("SoundSpeedProfile: custom interpolator and JSON round-trip",
          "[acoustics][environment]") {
    SoundSpeedProfile profile;
    profile.add_sample(0.0, 1500.0);
    profile.add_sample(100.0, 1520.0);
    profile.set_interpolator([](double depth, const std::vector<SoundSpeedSample>& samples) {
        return samples.empty() ? -1.0 : samples.front().speed_mps + depth;
    });

    REQUIRE(profile.interpolate(3.0) == Catch::Approx(1503.0));

    auto parsed = SoundSpeedProfile::from_json(profile.to_json());
    REQUIRE(parsed == SoundSpeedProfile::from_json("{\"samples\":[[0,1500],[100,1520]]}"));
    REQUIRE(parsed.interpolate(25.0) == Catch::Approx(1505.0));
}

TEST_CASE("SoundSpeedProfile: malformed JSON is ignored safely",
          "[acoustics][environment][defensive]") {
    auto missing = SoundSpeedProfile::from_json("{}");
    auto malformed_number = SoundSpeedProfile::from_json("{\"samples\":[[bad,1500],[10,1510]]}");
    auto negative_speed = SoundSpeedProfile::from_json("{\"samples\":[[0,-1],[5,1505]]}");

    REQUIRE(missing.empty());
    REQUIRE(malformed_number.size() == 1);
    REQUIRE(negative_speed.size() == 1);
    REQUIRE(negative_speed[0].speed_mps == Catch::Approx(1505.0));
}
