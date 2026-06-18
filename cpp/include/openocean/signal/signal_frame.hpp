#pragma once
/// @file signal_frame.hpp
/// @brief UnifiedSignalFrame — 统一信号帧（M01 统一格式，替换旧 SignalFrame+ArrayTimeSeries）。
///
/// 设计原则：
///   - 统一表达标量（声压）和矢量（振速/加速度 XYZ）多通道数据。
///   - 固定 64 字节 SignalHeader + ChannelType 数组 + 连续 double 数据。
///   - 流式序列化：serialize() → 网络字节序，可直接写入 socket/文件。
///   - 数据布局：interleaved（逐采样点交错），所有通道分量总分量数排列。

#include "channel_type.hpp"
#include "signal_header.hpp"
#include "openocean/core/parameter/parameter_set.hpp"
#include "openocean/base/result.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace openocean {
namespace signal {

/// @brief 统一信号帧——水声信号数据的一等交换格式。
///
/// 使用方式：
/// @code
///   UnifiedSignalFrame frame;
///   frame.set_header(sampling_rate_hz, samples_per_channel);
///   frame.add_scalar_channel();  // 声压通道
///   frame.add_vector_channels(); // 振速 XYZ 三通道
///   frame.data()[0] = 1.0;      // 写入采样值
///   auto bytes = frame.serialize(); // → 流式传输
/// @endcode
class UnifiedSignalFrame {
public:
    UnifiedSignalFrame() = default;

    // ---- 构建 ----
    /// @brief 设置帧头基本参数（自动计算 data_offset 和大小）。
    void set_header(std::uint32_t sample_rate_hz, std::uint32_t samples_per_channel,
                    std::uint64_t frame_id = 0, std::uint64_t timestamp_ns = 0);

    /// @brief 添加标量通道（声压/辅助）。
    void add_scalar_channel(ChannelType type = ChannelType::kScalarPressure);

    /// @brief 添加矢量通道组（XYZ 三通道）。
    void add_vector_velocity_channels();
    void add_vector_acceleration_channels();

    // ---- 查询 ----
    [[nodiscard]] const SignalHeader& header() const noexcept { return header_; }
    [[nodiscard]] const std::vector<ChannelType>& channel_types() const noexcept { return channel_types_; }
    [[nodiscard]] std::uint32_t sample_rate_hz() const noexcept { return header_.sample_rate_hz; }
    [[nodiscard]] std::uint32_t channel_count() const noexcept { return header_.channel_count; }
    [[nodiscard]] std::uint32_t samples_per_channel() const noexcept { return header_.samples_per_channel; }
    [[nodiscard]] std::uint32_t component_count() const noexcept;
    [[nodiscard]] std::size_t total_sample_count() const noexcept { return data_.size(); }
    [[nodiscard]] bool is_streaming() const noexcept { return header_.is_streaming(); }
    [[nodiscard]] bool empty() const noexcept { return header_.channel_count == 0; }

    // ---- 数据访问 ----
    [[nodiscard]] std::vector<double>& data() noexcept { return data_; }
    [[nodiscard]] const std::vector<double>& data() const noexcept { return data_; }
    [[nodiscard]] const core::ParameterSet& metadata() const noexcept { return metadata_; }
    void set_metadata(core::ParameterSet m) noexcept { metadata_ = std::move(m); }

    // ---- 流式序列化 ----
    /// @brief 序列化为网络字节序（大端）字节流，可直接写入 socket/文件。
    [[nodiscard]] std::vector<std::uint8_t> serialize() const;

    /// @brief 从字节流反序列化。
    [[nodiscard]] static Result<UnifiedSignalFrame> deserialize(std::span<const std::uint8_t> bytes) noexcept;

    // ---- 比较 ----
    bool operator==(const UnifiedSignalFrame& rhs) const noexcept;
    bool operator!=(const UnifiedSignalFrame& rhs) const noexcept { return !(*this == rhs); }

    // ---- JSON（调试/审计） ----
    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] static UnifiedSignalFrame from_json(std::string_view json) noexcept;

private:
    SignalHeader header_;
    std::vector<ChannelType> channel_types_;
    std::vector<double> data_;
    core::ParameterSet metadata_;
};

}  // namespace signal
}  // namespace openocean
