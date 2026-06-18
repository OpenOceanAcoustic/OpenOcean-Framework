#pragma once
/// @file propagation_product.hpp
/// @brief PropagationProduct + PropagationRequest — 传播模型输出（M01）。
///
/// P0 审计修复（2026-06-18）：PropagationCapability 已统一为 core::Capability
/// （constexpr BuiltinRegistry），避免 Manifest/PinType/Compiler 双套能力漂移。

#include "openocean/core/tensor/tensor.hpp"
#include "openocean/core/unit/unit.hpp"
#include "openocean/core/parameter/parameter_set.hpp"
#include "openocean/core/registry/builtin_registry.hpp"  // core::Capability

#include <cstdint>
#include <string>
#include <vector>

namespace openocean { namespace acoustics {

/// @brief 使用统一的 core::Capability（见 builtin_registry.hpp kBuiltinCapabilities）。
/// 位掩码操作通过 has_cap / operator| / operator& 实现。
using Capability = core::Capability;
using PropagationCapability = Capability;
using core::has_capability;

inline bool has_cap(Capability caps, Capability flag) noexcept { return core::has_capability(caps, flag); }

/// @brief 传播模型输出产物。
struct PropagationProduct {
    Capability capabilities = Capability::kNone;
    core::Tensor arrival_set;
    core::Tensor impulse_response;
    core::Tensor pressure_field;
    core::Tensor particle_velocity;
    core::Tensor transfer_function;
    core::Tensor transmission_loss;
    double center_frequency_hz = 0.0;
    double bandwidth_hz = 0.0;
    core::ParameterSet metadata;

    [[nodiscard]] bool has_arrivals() const noexcept { return has_cap(capabilities,Capability::kArrivals); }
    [[nodiscard]] bool has_impulse_response() const noexcept { return has_cap(capabilities,Capability::kImpulseResponse); }
    [[nodiscard]] bool has_pressure_field() const noexcept { return has_cap(capabilities,Capability::kCoherentPressure); }
    [[nodiscard]] bool has_coherent_pressure() const noexcept { return has_cap(capabilities,Capability::kCoherentPressure); }
    [[nodiscard]] bool has_incoherent_pressure() const noexcept { return has_cap(capabilities,Capability::kIncoherentPressure); }
    [[nodiscard]] bool has_particle_velocity() const noexcept { return has_cap(capabilities,Capability::kParticleVelocity); }
    [[nodiscard]] bool has_transfer_function() const noexcept { return has_cap(capabilities,Capability::kTransferFunction); }
    [[nodiscard]] bool has_transmission_loss() const noexcept { return has_cap(capabilities,Capability::kTransmissionLoss); }
    [[nodiscard]] bool empty() const noexcept { return capabilities==Capability::kNone; }

    bool operator==(const PropagationProduct& rhs) const noexcept;
    bool operator!=(const PropagationProduct& rhs) const noexcept { return !(*this == rhs); }
    std::string to_json() const;
    static PropagationProduct from_json(std::string_view json) noexcept;
};

struct PropagationRequest {
    double start_frequency_hz = 1000.0;
    double end_frequency_hz = 1000.0;
    Capability required_capabilities = Capability::kTransmissionLoss;
    int max_rays = 0;
    int max_modes = 0;
    core::ParameterSet model_params;
    std::string to_json() const;
    static PropagationRequest from_json(std::string_view json) noexcept;
};

}} // namespace
