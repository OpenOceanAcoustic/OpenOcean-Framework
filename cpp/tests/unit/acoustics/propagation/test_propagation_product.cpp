/// @file test_propagation_product.cpp — Propagation 全覆盖测试。
#include "openocean/acoustics/propagation/propagation_product.hpp"
#include <catch2/catch_test_macros.hpp>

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
    PropagationProduct p; p.capabilities = PropagationCapability::kTransmissionLoss; p.center_frequency_hz = 3000.0;
    auto j = p.to_json(); REQUIRE(j.find("3000") != std::string::npos);
}
