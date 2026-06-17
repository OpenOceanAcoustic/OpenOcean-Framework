#pragma once
/// @file propagation_product.hpp
/// @brief PropagationProduct + PropagationRequest — 传播模型输出（M01 数据契约重整）。
///
/// 审计要求：PropagationProduct 必须以原生方式表达 capability（非字符串字段）。
/// 支持的产物类型：arrivals, impulse_response, pressure_field,
/// particle_velocity, transfer_function, transmission_loss。

#include "openocean/core/tensor/tensor.hpp"
#include "openocean/core/unit/unit.hpp"
#include "openocean/core/parameter/parameter_set.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace openocean { namespace acoustics {

/// @brief 传播模型能力标志（位掩码，支持组合）。
enum class PropagationCapability : std::uint32_t {
    kNone              = 0,
    kArrivals          = 1 << 0,  ///< 声线/简正波到达结构
    kImpulseResponse   = 1 << 1,  ///< 时域信道冲激响应
    kPressureField     = 1 << 2,  ///< 相干声压场（复值）
    kIncoherentPressure= 1 << 3,  ///< 非相干声压场
    kParticleVelocity  = 1 << 4,  ///< 质点振速场
    kTransferFunction  = 1 << 5,  ///< 频域传递函数
    kTransmissionLoss  = 1 << 6,  ///< 传播损失场（仅能量级）
};
inline PropagationCapability operator|(PropagationCapability a, PropagationCapability b) { return static_cast<PropagationCapability>(static_cast<std::uint32_t>(a)|static_cast<std::uint32_t>(b)); }
inline bool has_capability(PropagationCapability caps, PropagationCapability flag) { return (static_cast<std::uint32_t>(caps)&static_cast<std::uint32_t>(flag))!=0; }

/// @brief 传播模型输出产物。
///
/// 携带原生 capability 标志 + 可选的多个物理场数据。
struct PropagationProduct {
    PropagationCapability capabilities = PropagationCapability::kNone;
    core::Tensor arrival_set;           ///< 到达结构（若有 kArrivals）
    core::Tensor impulse_response;     ///< 冲激响应（若有 kImpulseResponse）
    core::Tensor pressure_field;       ///< 声压场（若有 kPressureField）
    core::Tensor particle_velocity;    ///< 质点振速（若有 kParticleVelocity）
    core::Tensor transfer_function;    ///< 传递函数（若有 kTransferFunction）
    core::Tensor transmission_loss;    ///< 传播损失（若有 kTransmissionLoss）
    double center_frequency_hz = 0.0;  ///< 中心频率
    double bandwidth_hz = 0.0;         ///< 带宽
    core::ParameterSet metadata;       ///< 扩展元数据

    [[nodiscard]] bool has_arrivals()        const noexcept { return has_capability(capabilities, PropagationCapability::kArrivals); }
    [[nodiscard]] bool has_impulse_response() const noexcept { return has_capability(capabilities, PropagationCapability::kImpulseResponse); }
    [[nodiscard]] bool has_pressure_field()  const noexcept { return has_capability(capabilities, PropagationCapability::kPressureField); }
    [[nodiscard]] bool has_transmission_loss() const noexcept { return has_capability(capabilities, PropagationCapability::kTransmissionLoss); }
    [[nodiscard]] bool empty() const noexcept { return capabilities == PropagationCapability::kNone; }

    bool operator==(const PropagationProduct& rhs) const noexcept;
    bool operator!=(const PropagationProduct& rhs) const noexcept { return !(*this == rhs); }
    std::string to_json() const;
    static PropagationProduct from_json(std::string_view json) noexcept;
};

/// @brief 传播模型运行请求。
struct PropagationRequest {
    double start_frequency_hz = 1000.0;
    double end_frequency_hz = 1000.0;
    double frequency_step_hz = 0.0;
    PropagationCapability required_capabilities = PropagationCapability::kTransmissionLoss;
    int max_rays = 0;                ///< 最大声线数（0=自动）
    int max_modes = 0;               ///< 最大简正波数（0=自动）
    bool include_surface_duct = true;
    bool include_bottom_reflections = true;
    core::ParameterSet model_params;
    std::string to_json() const;
    static PropagationRequest from_json(std::string_view json) noexcept;
};

}} // namespace
