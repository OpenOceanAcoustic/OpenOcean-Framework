#pragma once
/// @file receiver_state.hpp
/// @brief ReceiverState + ArrayGeometry — 接收端模型（M01 数据契约重整）。
///
/// 审计要求：Receiver ≠ DT。层级为：
///   Receiver(物理平台/阵列) → DI/ArrayGain(指向性指数) → Detector/DT(检测阈值)
/// 接收端包含：平台状态、阵列几何、方向性图。

#include "openocean/core/spatial/geo_point.hpp"
#include "openocean/core/parameter/parameter_set.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace openocean { namespace acoustics {

/// @brief 水听器单元位置。
struct HydrophoneElement {
    core::GeoPoint position;        ///< 水听器位置（相对于阵列坐标系）
    double sensitivity_dB = 0.0;   ///< 灵敏度（dB re 1V/μPa）
    double phase_offset_deg = 0.0; ///< 相位偏移（度）
    bool is_active = true;         ///< 是否激活

    bool operator==(const HydrophoneElement& rhs) const noexcept;
    bool operator!=(const HydrophoneElement& rhs) const noexcept { return !(*this == rhs); }
};

/// @brief 阵列几何类型。
enum class ArrayType : std::uint8_t {
    kSingleHydrophone = 0,  ///< 单水听器
    kLineArray        = 1,  ///< 线列阵
    kPlanarArray      = 2,  ///< 平面阵
    kCylindricalArray = 3,  ///< 圆柱阵
    kSphericalArray   = 4,  ///< 球阵
    kTowedArray       = 5,  ///< 拖曳阵
    kCustom           = 99, ///< 自定义
};

/// @brief 接收阵列几何。
struct ArrayGeometry {
    ArrayType type = ArrayType::kSingleHydrophone;
    std::vector<HydrophoneElement> elements;  ///< 水听器单元列表
    double heading_deg = 0.0;                 ///< 阵列指向（度，0=北）
    double depth_m = 0.0;                     ///< 阵列深度（m，拖曳阵平均深度）
    double aperture_m = 0.0;                  ///< 孔径（m）
    core::ParameterSet metadata;

    [[nodiscard]] std::size_t element_count() const noexcept { return elements.size(); }
    [[nodiscard]] bool is_towed() const noexcept { return type == ArrayType::kTowedArray; }

    bool operator==(const ArrayGeometry& rhs) const noexcept;
    bool operator!=(const ArrayGeometry& rhs) const noexcept { return !(*this == rhs); }
    std::string to_json() const;
    static ArrayGeometry from_json(std::string_view json) noexcept;
};

/// @brief 接收指向性图案。
struct ReceiverDirectivityPattern {
    double horizontal_beamwidth_deg = 360.0; ///< 水平波束宽度
    double vertical_beamwidth_deg = 360.0;   ///< 垂直波束宽度
    double steering_azimuth_deg = 0.0;       ///< 主瓣方位角
    double steering_elevation_deg = 0.0;      ///< 主瓣俯仰角
    double directivity_index_dB = 0.0;       ///< 指向性指数 DI（dB）
    std::vector<double> pattern_table;       ///< 指向性查找表（dB）

    [[nodiscard]] bool is_omnidirectional() const noexcept {
        return horizontal_beamwidth_deg >= 360.0 && vertical_beamwidth_deg >= 360.0;
    }
    bool operator==(const ReceiverDirectivityPattern& rhs) const noexcept;
    bool operator!=(const ReceiverDirectivityPattern& rhs) const noexcept { return !(*this == rhs); }
};

/// @brief 接收端完整状态（物理平台级，非检测级）。
///
/// 注意：ReceiverState ≠ DT。DI/ArrayGain 在此层，Detector/DT 在 Processing 层。
struct ReceiverState {
    std::string receiver_id;                        ///< 接收端标识符
    core::GeoPoint position;                        ///< 当前位置
    ArrayGeometry array;                            ///< 阵列几何
    ReceiverDirectivityPattern directivity;          ///< 指向性图案
    double self_noise_dB = 0.0;                     ///< 自噪声级（dB re 1μPa）
    double sampling_rate_hz = 0.0;                  ///< 采样率（Hz）
    core::ParameterSet metadata;

    [[nodiscard]] bool is_single_hydrophone() const noexcept {
        return array.type == ArrayType::kSingleHydrophone && array.element_count() <= 1;
    }
    bool operator==(const ReceiverState& rhs) const noexcept;
    bool operator!=(const ReceiverState& rhs) const noexcept { return !(*this == rhs); }
    std::string to_json() const;
    static ReceiverState from_json(std::string_view json) noexcept;
};

}} // namespace
