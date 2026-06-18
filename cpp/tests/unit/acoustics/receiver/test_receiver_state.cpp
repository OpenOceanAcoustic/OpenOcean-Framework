/// @file test_receiver_state.cpp — ReceiverState contract tests.
#include "openocean/acoustics/receiver/receiver_state.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace openocean::acoustics;

TEST_CASE("ArrayGeometry: JSON round-trip", "[acoustics][receiver]") {
    ArrayGeometry geometry;
    geometry.type = ArrayType::kTowedArray;
    geometry.heading_deg = 35.0;
    geometry.depth_m = 120.0;
    geometry.aperture_m = 48.0;
    geometry.elements.resize(3);

    auto parsed = ArrayGeometry::from_json(geometry.to_json());
    REQUIRE(parsed == geometry);
}

TEST_CASE("ReceiverState: JSON round-trip", "[acoustics][receiver]") {
    ReceiverState receiver;
    receiver.receiver_id = "rx-01";
    receiver.self_noise_dB = 32.0;
    receiver.sampling_rate_hz = 48000.0;
    receiver.array.type = ArrayType::kLineArray;
    receiver.array.depth_m = 80.0;
    receiver.array.aperture_m = 24.0;
    receiver.array.elements.resize(2);
    receiver.directivity.horizontal_beamwidth_deg = 90.0;
    receiver.directivity.vertical_beamwidth_deg = 30.0;
    receiver.directivity.steering_azimuth_deg = 15.0;
    receiver.directivity.directivity_index_dB = 12.0;
    receiver.directivity.pattern_table = {0.0, -3.0, -6.0};

    auto parsed = ReceiverState::from_json(receiver.to_json());
    REQUIRE(parsed == receiver);
    REQUIRE_FALSE(parsed.is_single_hydrophone());
}

TEST_CASE("ReceiverState: invalid JSON returns default", "[acoustics][receiver]") {
    REQUIRE(ReceiverState::from_json("not json") == ReceiverState{});
}
