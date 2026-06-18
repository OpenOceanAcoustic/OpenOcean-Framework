#pragma once
/// @file channel_type.hpp
/// @brief ChannelType — 水声信号通道类型（M01 统一信号格式）。
///
/// 设计原则：
///   - 统一表达标量（声压）和矢量（振速/加速度 XYZ）通道。
///   - 每个通道类型定义了分量数（标量=1，矢量=3）。
///   - 总物理分量数 = sum(component_count(ch_type) for each channel)。
///
/// 流式传输使用 interleaved 布局：同一采样点内，所有通道的分量交错排列。

#include <cstdint>
#include <string_view>

namespace openocean {
namespace signal {

/// @brief 信号通道类型。
enum class ChannelType : std::uint8_t {
    kScalarPressure       = 0,   ///< 声压（1 分量，单位 Pa）
    kVectorVelocityX      = 1,   ///< 质点振速 X 分量（m/s）
    kVectorVelocityY      = 2,   ///< 质点振速 Y 分量（m/s）
    kVectorVelocityZ      = 3,   ///< 质点振速 Z 分量（m/s）
    kVectorAccelerationX  = 4,   ///< 加速度 X 分量（m/s²）
    kVectorAccelerationY  = 5,   ///< 加速度 Y 分量（m/s²）
    kVectorAccelerationZ  = 6,   ///< 加速度 Z 分量（m/s²）
    kAuxiliary            = 7,   ///< 辅助通道（1 分量，如深度/温度）
};

/// @brief 返回通道类型的分量数。
[[nodiscard]] constexpr std::uint8_t component_count(ChannelType ct) noexcept {
    switch (ct) {
    case ChannelType::kScalarPressure:       return 1;
    case ChannelType::kVectorVelocityX:      return 1;  // 单分量（组合为矢量）
    case ChannelType::kVectorVelocityY:      return 1;
    case ChannelType::kVectorVelocityZ:      return 1;
    case ChannelType::kVectorAccelerationX:  return 1;
    case ChannelType::kVectorAccelerationY:  return 1;
    case ChannelType::kVectorAccelerationZ:  return 1;
    case ChannelType::kAuxiliary:            return 1;
    }
    return 1;
}

/// @brief 判断通道类型是否属于矢量分量。
[[nodiscard]] constexpr bool is_vector_component(ChannelType ct) noexcept {
    switch (ct) {
    case ChannelType::kVectorVelocityX: case ChannelType::kVectorVelocityY: case ChannelType::kVectorVelocityZ:
    case ChannelType::kVectorAccelerationX: case ChannelType::kVectorAccelerationY: case ChannelType::kVectorAccelerationZ:
        return true;
    default: return false;
    }
}

/// @brief 返回可读名称。
[[nodiscard]] constexpr std::string_view to_string(ChannelType ct) noexcept {
    switch (ct) {
    case ChannelType::kScalarPressure:       return "Pressure";
    case ChannelType::kVectorVelocityX:      return "VelocityX";
    case ChannelType::kVectorVelocityY:      return "VelocityY";
    case ChannelType::kVectorVelocityZ:      return "VelocityZ";
    case ChannelType::kVectorAccelerationX:  return "AccelerationX";
    case ChannelType::kVectorAccelerationY:  return "AccelerationY";
    case ChannelType::kVectorAccelerationZ:  return "AccelerationZ";
    case ChannelType::kAuxiliary:            return "Auxiliary";
    }
    return "Unknown";
}

}  // namespace signal
}  // namespace openocean
