#pragma once
/// @file signal_header.hpp
/// @brief SignalHeader — 统一信号帧头（M01 统一信号格式，56 字节固定大小）。
///
/// 设计原则：
///   - 固定大小 56 字节，适合流式传输时快速解析。
///   - 包含 magic、version、frame_id、timestamp、采样率、通道数等核心元数据。
///   - data_offset 指向数据区起始（紧接头之后）。
///
/// 字节序：网络字节序（大端），序列化时转换。

#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace openocean {
namespace signal {

/// @brief Magic 常数："OOSF" (OpenOcean Signal Frame)。
constexpr std::uint32_t kSignalFrameMagic = 0x4F4F5346;

/// @brief 当前帧格式版本。
constexpr std::uint32_t kSignalFrameVersion = 1;

/// @brief 帧头固定大小（字节）。
constexpr std::uint32_t kSignalHeaderSize = 64;

/// @brief 统一信号帧头（固定 64 字节，适合流式传输）。
///
/// 布局（网络字节序）：
/// @code
///   Offset  Size  Field
///   0       4     magic (0x4F4F5346)
///   4       4     version (1)
///   8       8     frame_id
///   16      8     timestamp_ns
///   24      4     sample_rate_hz
///   28      4     channel_count
///   32      4     samples_per_channel
///   36      4     data_offset
///   40      4     data_size_bytes
///   44      4     center_frequency_hz (float)
///   48      4     bandwidth_hz (float)
///   52      4     channel_types_offset
///   56      4     channel_types_count
///   60      4     reserved
/// @endcode
struct SignalHeader {
    std::uint32_t magic              = kSignalFrameMagic;
    std::uint32_t version            = kSignalFrameVersion;
    std::uint64_t frame_id           = 0;       ///< 帧序号（流式单调递增，0=单帧）
    std::uint64_t timestamp_ns       = 0;       ///< 时间戳（ns，Unix epoch 或相对零时）
    std::uint32_t sample_rate_hz     = 0;       ///< 采样率（Hz）
    std::uint32_t channel_count      = 0;       ///< 通道总数
    std::uint32_t samples_per_channel = 0;      ///< 每通道采样数
    std::uint32_t data_offset        = kSignalHeaderSize; ///< 数据区偏移
    std::uint32_t data_size_bytes    = 0;       ///< 数据区字节数
    float        center_frequency_hz = 0.0f;    ///< 中心频率（Hz）
    float        bandwidth_hz        = 0.0f;    ///< 带宽（Hz）
    std::uint32_t channel_types_offset = kSignalHeaderSize; ///< 通道类型数组偏移
    std::uint32_t channel_types_count  = 0;     ///< 通道类型条目数
    std::uint32_t reserved           = 0;

    /// @brief 序列化为大端字节序。
    [[nodiscard]] std::vector<std::uint8_t> to_bytes() const noexcept;

    /// @brief 从大端字节序反序列化。
    /// @return true 如果 magic 匹配且 version 兼容。
    [[nodiscard]] static bool from_bytes(std::span<const std::uint8_t, kSignalHeaderSize> bytes,
                                          SignalHeader& header) noexcept;

    /// @brief 验证 magic 和 version。
    [[nodiscard]] bool valid() const noexcept {
        return magic == kSignalFrameMagic && version <= kSignalFrameVersion;
    }

    /// @brief 是否为流式帧（非单帧）。
    [[nodiscard]] bool is_streaming() const noexcept { return frame_id > 0; }

    bool operator==(const SignalHeader& rhs) const noexcept;
    bool operator!=(const SignalHeader& rhs) const noexcept { return !(*this == rhs); }
};

/// @brief 计算给定通道配置的总物理分量数。
[[nodiscard]] constexpr std::uint32_t total_components(
    std::uint32_t scalar_channels, std::uint32_t vector_channels) noexcept {
    return scalar_channels + vector_channels * 3;
}

}  // namespace signal
}  // namespace openocean
