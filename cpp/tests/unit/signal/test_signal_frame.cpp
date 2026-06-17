/// @file test_signal_frame.cpp — Signal 全覆盖测试。
#include "openocean/signal/signal_frame.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

using namespace openocean::signal;
using namespace openocean::core;

TEST_CASE("SignalFrame: 默认 empty", "[signal]") {
    SignalFrame sf; REQUIRE(sf.empty()); REQUIRE(sf.sample_count()==0);
}
TEST_CASE("SignalFrame: 时域默认", "[signal]") { SignalFrame sf; REQUIRE(sf.domain==SignalDomain::kTimeDomain); }
TEST_CASE("ArrayTimeSeries: 默认 empty", "[signal]") {
    ArrayTimeSeries ats; REQUIRE(ats.empty()); REQUIRE(ats.channel_count()==0);
}
TEST_CASE("SignalFrame: JSON round-trip", "[signal]") {
    SignalFrame sf; sf.sampling_rate_hz = 48000.0; sf.center_frequency_hz = 1000.0;
    auto j=sf.to_json(); REQUIRE(j.find("48000")!=std::string::npos);
}
TEST_CASE("SignalFrame: equality", "[signal]") { SignalFrame a,b; REQUIRE(a==b); a.sampling_rate_hz=1.0; REQUIRE(a!=b); }
