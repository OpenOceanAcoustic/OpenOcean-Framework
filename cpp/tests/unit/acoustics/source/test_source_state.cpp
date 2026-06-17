/// @file test_source_state.cpp — Source 系列全覆盖测试（M01 数据契约重整）。
#include "openocean/acoustics/source/source_state.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <cmath>

using namespace openocean::acoustics;
using namespace openocean::core;

TEST_CASE("SourceKinematics: 默认静止", "[acoustics][source]") {
    SourceKinematics k; REQUIRE(k.is_stationary()); REQUIRE(k.speed_mps() == Catch::Approx(0.0));
}
TEST_CASE("SourceKinematics: 运动状态", "[acoustics][source]") {
    SourceKinematics k; k.vx_mps=3.0; k.vy_mps=4.0;
    REQUIRE_FALSE(k.is_stationary()); REQUIRE(k.speed_mps() == Catch::Approx(5.0));
}
TEST_CASE("SourceRadiationPattern: 默认全向", "[acoustics][source]") {
    SourceRadiationPattern p; REQUIRE(p.is_omnidirectional());
}
TEST_CASE("SourceSignalSpec: 连续波", "[acoustics][source]") {
    SourceSignalSpec s; REQUIRE(s.is_continuous()); REQUIRE_FALSE(s.is_narrowband());
}
TEST_CASE("SourceState: 发射器 vs 被动目标", "[acoustics][source]") {
    SourceState s; REQUIRE(s.is_transmitter()); REQUIRE_FALSE(s.is_passive_target());
    s.is_active=false; REQUIRE(s.is_passive_target());
}
TEST_CASE("SourceState: equality", "[acoustics][source]") {
    SourceState a,b; REQUIRE(a==b);
    a.source_id="A"; REQUIRE(a!=b);
}
TEST_CASE("SourceState: JSON round-trip 基础", "[acoustics][source]") {
    SourceState s; s.source_id="test_src"; s.is_active=true;
    auto j=s.to_json(); REQUIRE(j.find("test_src")!=std::string::npos); REQUIRE(j.find("active\":true")!=std::string::npos);
}
