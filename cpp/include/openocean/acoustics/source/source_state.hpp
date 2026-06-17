#pragma once
/// @file source_state.hpp
/// @brief SourceState + SourceSignalSpec + SourceRadiationPattern — 声源模型（M01 数据契约重整）。
///
/// 审计依据：2026-06-17 被动声纳方程工作流系统架构审计
///   - Source 是顶级抽象；Transmitter 仅是特化，非唯一抽象。
///   - 声源状态包含：位置/姿态、运动学、辐射方向性、源级模型、信号规格。
///   - 所有对象携带 timestamp、coordinate_frame、units 和 data_provenance。
///
/// 设计模式：Value Object + Policy Struct

#include "openocean/core/spatial/geo_point.hpp"
#include "openocean/core/quantity/quantity.hpp"
#include "openocean/core/unit/unit.hpp"
#include "openocean/core/parameter/parameter_set.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace openocean {
namespace acoustics {

// =============================================================================
// SourceKinematics — 声源运动学
// =============================================================================

/// @brief 声源三维运动状态（位置 + 速度 + 加速度）。
struct SourceKinematics {
    core::GeoPoint position;          ///< 当前位置（WGS84 或本地笛卡尔）
    double vx_mps = 0.0;             ///< X 方向速度（m/s）
    double vy_mps = 0.0;             ///< Y 方向速度（m/s）
    double vz_mps = 0.0;             ///< Z 方向速度（m/s，向下为正）
    double ax_mps2 = 0.0;            ///< X 方向加速度（m/s²）
    double ay_mps2 = 0.0;            ///< Y 方向加速度（m/s²）
    double az_mps2 = 0.0;            ///< Z 方向加速度（m/s²）
    double timestamp_s = 0.0;        ///< 时间戳（相对运行零时，秒）

    [[nodiscard]] bool is_stationary() const noexcept {
        return vx_mps == 0.0 && vy_mps == 0.0 && vz_mps == 0.0;
    }
    [[nodiscard]] double speed_mps() const noexcept;

    bool operator==(const SourceKinematics& rhs) const noexcept;
    bool operator!=(const SourceKinematics& rhs) const noexcept { return !(*this == rhs); }
};

// =============================================================================
// SourceRadiationPattern — 声源辐射方向性
// =============================================================================

/// @brief 声源辐射方向性模型类型。
enum class RadiationPatternType : std::uint8_t {
    kOmnidirectional = 0,  ///< 全向（点源）
    kVerticalDipole   = 1, ///< 垂直偶极子
    kHorizontalDipole = 2, ///< 水平偶极子
    kUserDefined      = 99, ///< 用户自定义方向性文件
};

/// @brief 声源辐射方向性图案。
struct SourceRadiationPattern {
    RadiationPatternType type = RadiationPatternType::kOmnidirectional;
    double vertical_beamwidth_deg   = 360.0;   ///< 垂直波束宽度（度）
    double horizontal_beamwidth_deg = 360.0;   ///< 水平波束宽度（度）
    double steering_angle_deg       = 0.0;     ///< 主瓣俯仰角（度，0=水平）
    std::vector<double> user_pattern;          ///< 自定义方向性查找表（dB，相对主轴）
    std::string pattern_file;                  ///< 自定义方向性文件路径

    [[nodiscard]] bool is_omnidirectional() const noexcept {
        return type == RadiationPatternType::kOmnidirectional;
    }

    bool operator==(const SourceRadiationPattern& rhs) const noexcept;
    bool operator!=(const SourceRadiationPattern& rhs) const noexcept { return !(*this == rhs); }
};

// =============================================================================
// SourceLevelModel — 源级计算模型
// =============================================================================

/// @brief 源级计算模型类型。
enum class SourceLevelModelType : std::uint8_t {
    kUserSpecified = 0,   ///< 用户指定固定源级
    kShipRadiated   = 1,  ///< 舰船辐射噪声模型（RANDI/SANDI 类）
    kExplosive     = 2,   ///< 爆炸声源模型（SUS/MK）
    kMechanical    = 3,   ///< 机械噪声模型
    kBioacoustic   = 4,   ///< 生物声学模型
};

/// @brief 源级计算模型参数（Policy Struct 模式）。
struct SourceLevelModel {
    SourceLevelModelType type = SourceLevelModelType::kUserSpecified;
    double source_level_dB = 0.0;               ///< 用户指定源级（dB re 1μPa @ 1m）
    double reference_frequency_hz = 1000.0;      ///< 参考频率（Hz）
    core::Quantity  source_level;                ///< 源级（带单位）
    core::ParameterSet model_params;             ///< 模型特定参数

    bool operator==(const SourceLevelModel& rhs) const noexcept;
    bool operator!=(const SourceLevelModel& rhs) const noexcept { return !(*this == rhs); }
};

// =============================================================================
// SourceSignalSpec — 声源信号规格
// =============================================================================

/// @brief 信号类型（审计要求：pulse/CW/broadband/narrowband/ship-radiated/measured/replayed/user-defined）。
enum class SignalType : std::uint8_t {
    kCW           = 0,  ///< 连续波（单频）
    kPulse        = 1,  ///< 脉冲（瞬态）
    kBroadband    = 2,  ///< 宽带噪声
    kNarrowband   = 3,  ///< 窄带（多频线谱）
    kShipRadiated = 4,  ///< 舰船辐射噪声
    kMeasured     = 5,  ///< 实测信号（从文件加载）
    kReplayed     = 6,  ///< 回放信号（从历史运行）
    kUserDefined  = 99, ///< 用户自定义波形
};

/// @brief 声源信号规格。
struct SourceSignalSpec {
    SignalType type = SignalType::kCW;
    double center_frequency_hz = 1000.0;         ///< 中心频率（Hz）
    double bandwidth_hz = 0.0;                   ///< 带宽（Hz，0=单频）
    double pulse_duration_s = 0.0;               ///< 脉冲持续时间（s，0=连续）
    double source_level_dB = 180.0;              ///< 源级（dB re 1μPa @ 1m）
    std::vector<double> line_frequencies_hz;     ///< 线谱频率列表（窄带模式）
    std::vector<double> line_levels_dB;          ///< 线谱级（dB）
    std::string signal_file;                     ///< 信号文件路径（measured/replayed 模式）
    core::ParameterSet extended_params;          ///< 扩展参数

    [[nodiscard]] bool is_continuous() const noexcept { return pulse_duration_s == 0.0; }
    [[nodiscard]] bool is_narrowband() const noexcept { return type == SignalType::kNarrowband; }

    bool operator==(const SourceSignalSpec& rhs) const noexcept;
    bool operator!=(const SourceSignalSpec& rhs) const noexcept { return !(*this == rhs); }

    std::string to_json() const;
    static SourceSignalSpec from_json(std::string_view json) noexcept;
};

// =============================================================================
// SourceState — 完整的声源状态
// =============================================================================

/// @brief 声源完整状态（审计要求：辐射源/目标，非仅发射器）。
///
/// 组合：运动学 + 方向性 + 源级模型 + 信号规格。
/// Transmitter 是 Source 的一种特化（主动发射），不应是唯一抽象。
struct SourceState {
    std::string source_id;                       ///< 声源标识符
    SourceKinematics kinematics;                 ///< 运动状态
    SourceRadiationPattern radiation_pattern;    ///< 辐射方向性
    SourceLevelModel level_model;                ///< 源级模型
    SourceSignalSpec signal_spec;                ///< 信号规格
    bool is_active = true;                       ///< 是否主动发射（v.s. 被动目标散射）
    core::ParameterSet metadata;                 ///< 扩展元数据

    [[nodiscard]] bool is_transmitter() const noexcept { return is_active; }
    [[nodiscard]] bool is_passive_target() const noexcept { return !is_active; }

    bool operator==(const SourceState& rhs) const noexcept;
    bool operator!=(const SourceState& rhs) const noexcept { return !(*this == rhs); }

    std::string to_json() const;
    static SourceState from_json(std::string_view json) noexcept;
};

}} // namespace
