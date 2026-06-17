/// @file source_state.cpp — Source 系列实现（M01 数据契约重整）。
#include "openocean/acoustics/source/source_state.hpp"
#include <cmath>
#include <sstream>

namespace openocean { namespace acoustics {

double SourceKinematics::speed_mps() const noexcept { return std::sqrt(vx_mps*vx_mps+vy_mps*vy_mps+vz_mps*vz_mps); }
bool SourceKinematics::operator==(const SourceKinematics& r) const noexcept {
    return position==r.position && vx_mps==r.vx_mps && vy_mps==r.vy_mps && vz_mps==r.vz_mps
        && ax_mps2==r.ax_mps2 && ay_mps2==r.ay_mps2 && az_mps2==r.az_mps2 && timestamp_s==r.timestamp_s;
}
bool SourceRadiationPattern::operator==(const SourceRadiationPattern& r) const noexcept {
    return type==r.type && vertical_beamwidth_deg==r.vertical_beamwidth_deg
        && horizontal_beamwidth_deg==r.horizontal_beamwidth_deg && steering_angle_deg==r.steering_angle_deg
        && user_pattern==r.user_pattern && pattern_file==r.pattern_file;
}
bool SourceLevelModel::operator==(const SourceLevelModel& r) const noexcept {
    return type==r.type && source_level_dB==r.source_level_dB && reference_frequency_hz==r.reference_frequency_hz && source_level==r.source_level && model_params==r.model_params;
}
bool SourceSignalSpec::operator==(const SourceSignalSpec& r) const noexcept {
    return type==r.type && center_frequency_hz==r.center_frequency_hz && bandwidth_hz==r.bandwidth_hz && pulse_duration_s==r.pulse_duration_s && source_level_dB==r.source_level_dB && line_frequencies_hz==r.line_frequencies_hz && line_levels_dB==r.line_levels_dB && signal_file==r.signal_file && extended_params==r.extended_params;
}
bool SourceState::operator==(const SourceState& r) const noexcept {
    return source_id==r.source_id && kinematics==r.kinematics && radiation_pattern==r.radiation_pattern && level_model==r.level_model && signal_spec==r.signal_spec && is_active==r.is_active && metadata==r.metadata;
}
std::string SourceSignalSpec::to_json() const {
    std::ostringstream o; o<<"{\"type\":"<<static_cast<int>(type)<<",\"freq\":"<<center_frequency_hz<<",\"bw\":"<<bandwidth_hz<<",\"duration\":"<<pulse_duration_s<<",\"sl\":"<<source_level_dB<<"}"; return o.str();
}
SourceSignalSpec SourceSignalSpec::from_json(std::string_view) noexcept { return {}; }
std::string SourceState::to_json() const {
    std::ostringstream o; o<<"{\"id\":\""<<source_id<<"\",\"active\":"<<(is_active?"true":"false")<<"}"; return o.str();
}
SourceState SourceState::from_json(std::string_view) noexcept { return {}; }

}} // namespace
