#pragma once
/// @file sound_speed_profile.hpp
/// @brief SoundSpeedProfile — 声速剖面（M01，Strategy 插值模式）。
///
/// 设计模式：Strategy (可插拔插值算法) + Policy (AcousticsPolicy 控制外推)
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace openocean { namespace acoustics {

struct SoundSpeedSample { double depth_m=0.0, speed_mps=0.0;
    bool operator==(const SoundSpeedSample&r)const noexcept{return depth_m==r.depth_m&&speed_mps==r.speed_mps;} };

/// @brief 可插拔插值策略。
using SSPInterpolator = std::function<double(double depth_m, const std::vector<SoundSpeedSample>& samples)>;

class SoundSpeedProfile {
public:
    SoundSpeedProfile()=default;

    void add_sample(double depth_m, double speed_mps);
    bool from_arrays(const double* depths, const double* speeds, std::size_t count);

    [[nodiscard]] std::size_t size() const noexcept { return samples_.size(); }
    [[nodiscard]] bool empty() const noexcept { return samples_.empty(); }
    [[nodiscard]] const SoundSpeedSample& operator[](std::size_t i) const noexcept { return samples_[i]; }
    [[nodiscard]] const std::vector<SoundSpeedSample>& samples() const noexcept { return samples_; }

    /// @brief 插值（默认线性，可通过 set_interpolator 替换）。
    [[nodiscard]] double interpolate(double depth_m) const noexcept;
    void set_interpolator(SSPInterpolator interp) noexcept { interpolator_ = std::move(interp); }

    [[nodiscard]] static double linear_interp(double depth, const std::vector<SoundSpeedSample>& s) noexcept;

    [[nodiscard]] double min_speed() const noexcept;
    [[nodiscard]] double max_speed() const noexcept;
    [[nodiscard]] double min_depth() const noexcept;
    [[nodiscard]] double max_depth() const noexcept;

    bool operator==(const SoundSpeedProfile&r)const noexcept{return samples_==r.samples_;}
    bool operator!=(const SoundSpeedProfile&r)const noexcept{return !(*this==r);}

    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] static SoundSpeedProfile from_json(std::string_view json) noexcept;

private:
    std::vector<SoundSpeedSample> samples_;
    SSPInterpolator interpolator_ = linear_interp;
};

}} // namespace
