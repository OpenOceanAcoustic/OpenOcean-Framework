/// @file sound_speed_profile.cpp — SSP 实现（M01，Strategy 插值）。
#include "openocean/acoustics/environment/sound_speed_profile.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>

namespace openocean { namespace acoustics {

void SoundSpeedProfile::add_sample(double d, double s) {
    if (s <= 0.0) return;
    samples_.push_back({d, s});
    std::sort(samples_.begin(), samples_.end(),
              [](auto& a, auto& b) { return a.depth_m < b.depth_m; });
}

bool SoundSpeedProfile::from_arrays(const double* dd, const double* ss, std::size_t n) {
    if (!dd || !ss || n == 0) return false;
    samples_.clear();
    samples_.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (ss[i] > 0.0) samples_.push_back({dd[i], ss[i]});
    }
    std::sort(samples_.begin(), samples_.end(),
              [](auto& a, auto& b) { return a.depth_m < b.depth_m; });
    return !samples_.empty();
}

double SoundSpeedProfile::linear_interp(double depth, const std::vector<SoundSpeedSample>& s) noexcept {
    if (s.empty()) return std::numeric_limits<double>::quiet_NaN();
    if (s.size() == 1) return s[0].speed_mps;
    if (depth <= s.front().depth_m) return s.front().speed_mps;
    if (depth >= s.back().depth_m) return s.back().speed_mps;
    for (std::size_t i = 1; i < s.size(); ++i) {
        if (depth <= s[i].depth_m) {
            double t = (depth - s[i - 1].depth_m) / (s[i].depth_m - s[i - 1].depth_m);
            return s[i - 1].speed_mps + t * (s[i].speed_mps - s[i - 1].speed_mps);
        }
    }
    return std::numeric_limits<double>::quiet_NaN();
}

double SoundSpeedProfile::interpolate(double d) const noexcept {
    return interpolator_(d, samples_);
}

double SoundSpeedProfile::min_speed() const noexcept {
    if (samples_.empty()) return std::numeric_limits<double>::quiet_NaN();
    auto it = std::min_element(samples_.begin(), samples_.end(),
        [](auto& a, auto& b) { return a.speed_mps < b.speed_mps; });
    return it->speed_mps;
}

double SoundSpeedProfile::max_speed() const noexcept {
    if (samples_.empty()) return std::numeric_limits<double>::quiet_NaN();
    auto it = std::max_element(samples_.begin(), samples_.end(),
        [](auto& a, auto& b) { return a.speed_mps < b.speed_mps; });
    return it->speed_mps;
}

double SoundSpeedProfile::min_depth() const noexcept {
    return samples_.empty() ? std::numeric_limits<double>::quiet_NaN() : samples_.front().depth_m;
}

double SoundSpeedProfile::max_depth() const noexcept {
    return samples_.empty() ? std::numeric_limits<double>::quiet_NaN() : samples_.back().depth_m;
}

std::string SoundSpeedProfile::to_json() const {
    std::ostringstream oss;
    oss << "{\"samples\":[";
    for (std::size_t i = 0; i < samples_.size(); ++i) {
        if (i > 0) oss << ",";
        oss << "[" << samples_[i].depth_m << "," << samples_[i].speed_mps << "]";
    }
    oss << "]}";
    return oss.str();
}

SoundSpeedProfile SoundSpeedProfile::from_json(std::string_view json) noexcept {
    SoundSpeedProfile ssp;
    auto pos = json.find("\"samples\":[");
    if (pos == std::string_view::npos) return ssp;
    pos += 11;
    while (pos < json.size() && json[pos] != ']') {
        if (json[pos] == '[') {
            auto comma = json.find(',', pos);
            auto end = json.find(']', pos);
            if (comma != std::string_view::npos && end != std::string_view::npos) {
                try {
                    double d = std::stod(std::string(json.substr(pos + 1, comma - pos - 1)));
                    double s = std::stod(std::string(json.substr(comma + 1, end - comma - 1)));
                    ssp.add_sample(d, s);
                } catch (...) {}
            }
            pos = end + 1;
        } else {
            ++pos;
        }
    }
    return ssp;
}

}} // namespace
