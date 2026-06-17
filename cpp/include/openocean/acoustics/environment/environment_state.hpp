#pragma once
/// @file environment_state.hpp
/// @brief EnvironmentState — 声学环境聚合状态（M01 数据契约重整）。
///
/// 审计要求：EnvironmentState 是顶级共享契约，非仅 SSP+Bathymetry。
/// 支持 2D/2.5D/3D 静态/动态场、多时间步更新、AI 反演结果。

#include "openocean/acoustics/environment/sound_speed_profile.hpp"
#include "openocean/acoustics/environment/seabed_spec.hpp"
#include "openocean/core/parameter/parameter_set.hpp"
#include "openocean/core/tensor/tensor.hpp"

#include <cstdint>
#include <string>

namespace openocean { namespace acoustics {

/// @brief 环境维度。
enum class EnvironmentDimension : std::uint8_t { k2D = 0, k2p5D = 1, k3D = 2 };

/// @brief 声学环境聚合状态。
///
/// 所有声学模型（Bellhop/Kraken/RAM）从此结构读取环境输入。
struct EnvironmentState {
    SoundSpeedProfile ssp;                   ///< 声速剖面（1D，深度方向）
    core::Tensor sound_speed_field;          ///< 2D/2.5D/3D 声速场（可选，替代 SSP）
    core::Tensor bathymetry_grid;            ///< 海底地形网格
    SeabedSpec seabed;                       ///< 海底沉积物参数
    core::Tensor temperature_field;          ///< 温度场（可选）
    core::Tensor salinity_field;             ///< 盐度场（可选）
    double sea_surface_roughness_m = 0.0;    ///< 海面粗糙度 RMS（m）
    double wind_speed_mps = 0.0;             ///< 风速（m/s）
    EnvironmentDimension dimension = EnvironmentDimension::k2D;
    std::string data_source;                 ///< 数据来源描述（离线文件/实时流/AI反演）
    core::ParameterSet metadata;             ///< 扩展元数据

    [[nodiscard]] bool has_3d_ssp() const noexcept { return !sound_speed_field.empty(); }
    [[nodiscard]] bool empty() const noexcept { return ssp.empty() && sound_speed_field.empty(); }

    bool operator==(const EnvironmentState& rhs) const noexcept;
    bool operator!=(const EnvironmentState& rhs) const noexcept { return !(*this == rhs); }
    std::string to_json() const;
    static EnvironmentState from_json(std::string_view json) noexcept;
};

}} // namespace
