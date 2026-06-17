#pragma once
/// @file signal_frame.hpp
/// @brief SignalFrame + ArrayTimeSeries — 信号数据帧（M01 数据契约重整）。
///
/// 审计要求：信号层接收 SourceSignalSpec + PropagationProduct + NoiseField
/// + ReceiverState 生成可处理的接收信号。SignalFrame 是基本数据单元。

#include "openocean/core/tensor/tensor.hpp"
#include "openocean/core/unit/unit.hpp"
#include "openocean/core/parameter/parameter_set.hpp"

#include <cstdint>
#include <string>

namespace openocean { namespace signal {

/// @brief 信号表示域（审计：time/frequency/baseband/passband/complex_envelope/beam_domain）。
enum class SignalDomain : std::uint8_t {
    kTimeDomain       = 0,  ///< 时域实信号
    kFrequencyDomain   = 1, ///< 频域复信号
    kComplexEnvelope   = 2, ///< 复包络（基带）
    kBeamDomain        = 3, ///< 波束域
    kFeatureStream     = 4, ///< 特征流
};

/// @brief 一帧信号数据（时间/频率 + 元数据）。
///
/// 所有信号处理模块通过 SignalFrame 交换数据。
struct SignalFrame {
    core::Tensor data;                   ///< 信号数据（[samples] 或 [channels×samples] 或 [beams×samples]）
    SignalDomain domain = SignalDomain::kTimeDomain;
    double center_frequency_hz = 0.0;    ///< 中心频率（Hz）
    double bandwidth_hz = 0.0;           ///< 带宽（Hz）
    double sampling_rate_hz = 0.0;       ///< 采样率（Hz）
    double start_time_s = 0.0;           ///< 起始时间（s）
    std::string coordinate_frame;        ///< 坐标系（如 "array_local"）
    core::ParameterSet metadata;

    [[nodiscard]] bool empty() const noexcept { return data.empty(); }
    [[nodiscard]] std::size_t sample_count() const noexcept { return data.size(); }

    bool operator==(const SignalFrame& rhs) const noexcept;
    bool operator!=(const SignalFrame& rhs) const noexcept { return !(*this == rhs); }
    std::string to_json() const;
    static SignalFrame from_json(std::string_view json) noexcept;
};

/// @brief 阵列多通道时间序列。
struct ArrayTimeSeries {
    core::Tensor data;                   ///< 数据（[channels×samples]）
    std::vector<std::string> channel_names; ///< 通道名称
    double sampling_rate_hz = 0.0;
    double start_time_s = 0.0;
    core::ParameterSet metadata;

    [[nodiscard]] std::size_t channel_count() const noexcept { return data.ndim()>0 ? data.shape()[0] : 0; }
    [[nodiscard]] bool empty() const noexcept { return data.empty(); }

    bool operator==(const ArrayTimeSeries& rhs) const noexcept;
    bool operator!=(const ArrayTimeSeries& rhs) const noexcept { return !(*this == rhs); }
    std::string to_json() const;
    static ArrayTimeSeries from_json(std::string_view json) noexcept;
};

}} // namespace
