/// @file test_propagation_product.cpp — Propagation 全覆盖测试。
#include "openocean/acoustics/propagation/propagation_product.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

using namespace openocean::acoustics;

TEST_CASE("PropagationCapability: 位掩码组合", "[acoustics][propagation]") {
    auto caps = PropagationCapability::kArrivals | PropagationCapability::kTransmissionLoss;
    REQUIRE(has_capability(caps, PropagationCapability::kArrivals));
    REQUIRE(has_capability(caps, PropagationCapability::kTransmissionLoss));
    REQUIRE_FALSE(has_capability(caps, PropagationCapability::kImpulseResponse));
}
TEST_CASE("PropagationProduct: empty 检测", "[acoustics][propagation]") {
    PropagationProduct p; REQUIRE(p.empty());
    p.capabilities = PropagationCapability::kTransmissionLoss; REQUIRE_FALSE(p.empty());
}
TEST_CASE("PropagationProduct: capability 查询", "[acoustics][propagation]") {
    PropagationProduct p; p.capabilities = PropagationCapability::kPressureField | PropagationCapability::kArrivals;
    REQUIRE(p.has_pressure_field()); REQUIRE(p.has_arrivals()); REQUIRE_FALSE(p.has_impulse_response());
}
TEST_CASE("PropagationRequest: 默认构造", "[acoustics][propagation]") {
    PropagationRequest r; REQUIRE(r.required_capabilities == PropagationCapability::kTransmissionLoss);
    REQUIRE(r.start_frequency_hz == Catch::Approx(1000.0));
}
TEST_CASE("PropagationProduct: JSON round-trip", "[acoustics][propagation]") {
    PropagationProduct p; p.capabilities = PropagationCapability::kTransmissionLoss; p.center_frequency_hz = 3000.0; p.bandwidth_hz = 200.0;
    auto j = p.to_json(); REQUIRE(j.find("3000") != std::string::npos);
    auto parsed = PropagationProduct::from_json(j);
    REQUIRE(parsed == p);
}

TEST_CASE("PropagationRequest: JSON round-trip", "[acoustics][propagation]") {
    PropagationRequest r;
    r.start_frequency_hz = 100.0;
    r.end_frequency_hz = 300.0;
    r.required_capabilities = Capability::kArrivals | Capability::kImpulseResponse;
    r.max_rays = 50;
    r.max_modes = 8;
    auto parsed = PropagationRequest::from_json(r.to_json());
    REQUIRE(parsed.start_frequency_hz == Catch::Approx(r.start_frequency_hz));
    REQUIRE(parsed.end_frequency_hz == Catch::Approx(r.end_frequency_hz));
    REQUIRE(parsed.required_capabilities == r.required_capabilities);
    REQUIRE(parsed.max_rays == r.max_rays);
    REQUIRE(parsed.max_modes == r.max_modes);
}

TEST_CASE("PropagationProduct: invalid JSON returns empty", "[acoustics][propagation]") {
    REQUIRE(PropagationProduct::from_json("not json").empty());
}
