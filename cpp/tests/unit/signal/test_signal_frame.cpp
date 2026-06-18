/// @file test_signal_frame.cpp — UnifiedSignalFrame + SignalHeader 全覆盖测试（M01 统一格式）。
#include "openocean/signal/signal_frame.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <cstring>
#include <vector>

using namespace openocean::signal;

TEST_CASE("SignalHeader: 默认有效", "[signal][header]") {
    SignalHeader h; REQUIRE(h.valid()); REQUIRE(h.magic == kSignalFrameMagic);
    REQUIRE_FALSE(h.is_streaming());
}
TEST_CASE("SignalHeader: 流式帧检测", "[signal][header]") {
    SignalHeader h; h.frame_id = 1; REQUIRE(h.is_streaming());
}
TEST_CASE("SignalHeader: to_bytes/from_bytes round-trip", "[signal][header]") {
    SignalHeader h; h.sample_rate_hz = 48000; h.channel_count = 4;
    h.samples_per_channel = 1024; h.frame_id = 42; h.timestamp_ns = 123456789;
    h.center_frequency_hz = 1000.0f; h.bandwidth_hz = 500.0f;
    auto bytes = h.to_bytes();
    REQUIRE(bytes.size() == kSignalHeaderSize);

    SignalHeader h2; std::span<const std::uint8_t, kSignalHeaderSize> sp(bytes.data(), kSignalHeaderSize);
    REQUIRE(SignalHeader::from_bytes(sp, h2));
    REQUIRE(h2.sample_rate_hz == 48000); REQUIRE(h2.channel_count == 4);
    REQUIRE(h2.samples_per_channel == 1024); REQUIRE(h2.frame_id == 42);
    REQUIRE(h2.center_frequency_hz == Catch::Approx(1000.0f));
}

TEST_CASE("ChannelType: component_count", "[signal][channel]") {
    REQUIRE(component_count(ChannelType::kScalarPressure) == 1);
    REQUIRE(component_count(ChannelType::kVectorVelocityX) == 1);
    REQUIRE(component_count(ChannelType::kAuxiliary) == 1);
}
TEST_CASE("ChannelType: is_vector_component", "[signal][channel]") {
    REQUIRE_FALSE(is_vector_component(ChannelType::kScalarPressure));
    REQUIRE(is_vector_component(ChannelType::kVectorVelocityZ));
    REQUIRE(is_vector_component(ChannelType::kVectorAccelerationX));
}

TEST_CASE("UnifiedSignalFrame: 构建标量通道帧", "[signal][frame]") {
    UnifiedSignalFrame f; f.set_header(48000, 256);
    f.add_scalar_channel(); // 1 声压通道
    REQUIRE(f.channel_count() == 1); REQUIRE(f.sample_rate_hz() == 48000);
    REQUIRE_FALSE(f.is_streaming()); REQUIRE(f.empty() == false);

    f.data().resize(256, 0.0); f.data()[0] = 1.5;
    REQUIRE(f.data()[0] == Catch::Approx(1.5));
}
TEST_CASE("UnifiedSignalFrame: 构建矢量通道帧", "[signal][frame]") {
    UnifiedSignalFrame f; f.set_header(96000, 512);
    f.add_scalar_channel();              // ch0: 声压
    f.add_vector_velocity_channels();    // ch1-3: 振速 XYZ
    REQUIRE(f.channel_count() == 4);
    REQUIRE(f.component_count() == 4); // 1P + 3V = 4 分量（每个分量1 component）
}
TEST_CASE("UnifiedSignalFrame: 序列化 round-trip", "[signal][frame]") {
    UnifiedSignalFrame f; f.set_header(48000, 128, 1, 1000);
    f.add_scalar_channel(ChannelType::kScalarPressure);
    f.data().resize(128, 0.5);

    auto bytes = f.serialize();
    auto result = UnifiedSignalFrame::deserialize(bytes);
    REQUIRE(result.ok());
    REQUIRE(result.value() == f);
}
TEST_CASE("UnifiedSignalFrame: 反序列化空数据报错", "[signal][frame]") {
    std::vector<std::uint8_t> empty;
    auto r = UnifiedSignalFrame::deserialize(empty);
    REQUIRE(r.is_error());
}
TEST_CASE("UnifiedSignalFrame: 流式帧 ID 递增", "[signal][frame]") {
    UnifiedSignalFrame f1,f2; f1.set_header(48000,100,1); f2.set_header(48000,100,2);
    REQUIRE(f1.is_streaming()); REQUIRE(f2.is_streaming());
    REQUIRE(f1 != f2);
}

TEST_CASE("UnifiedSignalFrame: JSON round-trip", "[signal][frame]") {
    UnifiedSignalFrame f;
    f.set_header(48000, 4, 9, 123);
    f.add_scalar_channel(ChannelType::kScalarPressure);
    f.add_vector_velocity_channels();
    f.data() = {1.0, 2.0, 3.0, 4.0};
    auto parsed = UnifiedSignalFrame::from_json(f.to_json());
    REQUIRE(parsed == f);
}

TEST_CASE("UnifiedSignalFrame: invalid JSON returns default frame", "[signal][frame]") {
    UnifiedSignalFrame f = UnifiedSignalFrame::from_json("{bad json");
    REQUIRE(f.empty());
}
