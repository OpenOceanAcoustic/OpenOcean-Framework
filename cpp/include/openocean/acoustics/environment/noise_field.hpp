#pragma once
/// @file noise_field.hpp
/// @brief NoiseField — 环境噪声场（M01 数据契约重整）。
///
/// 审计要求：Noise 独立于 Propagation，非 PropagationProduct 的附属字段。
/// NoiseField 聚合环境噪声（ambient/shipping/wind/rain/biologic）+ 混响场。

#include "openocean/core/tensor/tensor.hpp"
#include "openocean/core/parameter/parameter_set.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace openocean { namespace acoustics {

/// @brief 噪声源类型。
enum class NoiseSourceType : std::uint8_t {
    kAmbient    = 0,  ///< 环境背景噪声
    kShipping   = 1,  ///< 航运噪声
    kWind       = 2,  ///< 风成噪声
    kRain       = 3,  ///< 降雨噪声
    kBiologic   = 4,  ///< 生物噪声
    kIndustrial = 5,  ///< 工业噪声
    kCustom     = 99, ///< 自定义
};

/// @brief 噪声分量（轻量级值对象，空间场通过 shared_ptr<Tensor> 共享）。
struct NoiseComponent {
    NoiseSourceType type = NoiseSourceType::kAmbient;
    double level_dB = 0.0;              ///< 噪声级（dB re 1μPa）
    double center_frequency_hz = 1000.0;
    std::shared_ptr<core::Tensor> spatial_distribution; ///< 空间分布（可选，shared_ptr 共享）
    core::ParameterSet params;

    bool operator==(const NoiseComponent& r) const noexcept;
    bool operator!=(const NoiseComponent& r) const noexcept { return !(*this == r); }
};

/// @brief 环境噪声场（审计要求：一等契约，非 PropagationProduct 附属）。
struct NoiseField {
    std::vector<NoiseComponent> components;  ///< 噪声分量列表
    double total_level_dB = 0.0;             ///< 总噪声级（dB）
    double center_frequency_hz = 1000.0;
    double bandwidth_hz = 0.0;
    core::ParameterSet metadata;

    [[nodiscard]] bool empty() const noexcept { return components.empty(); }
    [[nodiscard]] std::size_t component_count() const noexcept { return components.size(); }
    void add_component(const NoiseComponent& c);

    bool operator==(const NoiseField& r) const noexcept;
    bool operator!=(const NoiseField& r) const noexcept { return !(*this == r); }
    std::string to_json() const;
    static NoiseField from_json(std::string_view json) noexcept;
};

}} // namespace
