/// @file source_state.cpp — Source 系列实现（M01 数据契约重整）。
#include "openocean/acoustics/source/source_state.hpp"
#include <cmath>
#include <nlohmann/json.hpp>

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
    nlohmann::json j;
    j["type"] = static_cast<int>(type);
    j["center_frequency_hz"] = center_frequency_hz;
    j["bandwidth_hz"] = bandwidth_hz;
    j["pulse_duration_s"] = pulse_duration_s;
    j["source_level_dB"] = source_level_dB;
    j["line_frequencies_hz"] = line_frequencies_hz;
    j["line_levels_dB"] = line_levels_dB;
    j["signal_file"] = signal_file;
    return j.dump();
}
SourceSignalSpec SourceSignalSpec::from_json(std::string_view json_text) noexcept {
    SourceSignalSpec spec;
    auto j = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return spec;
    spec.type = static_cast<SignalType>(j.value("type", static_cast<int>(spec.type)));
    spec.center_frequency_hz = j.value("center_frequency_hz", j.value("freq", spec.center_frequency_hz));
    spec.bandwidth_hz = j.value("bandwidth_hz", j.value("bw", spec.bandwidth_hz));
    spec.pulse_duration_s = j.value("pulse_duration_s", j.value("duration", spec.pulse_duration_s));
    spec.source_level_dB = j.value("source_level_dB", j.value("sl", spec.source_level_dB));
    spec.line_frequencies_hz = j.value("line_frequencies_hz", spec.line_frequencies_hz);
    spec.line_levels_dB = j.value("line_levels_dB", spec.line_levels_dB);
    spec.signal_file = j.value("signal_file", spec.signal_file);
    return spec;
}
std::string SourceState::to_json() const {
    nlohmann::json j;
    j["id"] = source_id;
    j["active"] = is_active;
    j["kinematics"] = {
        {"vx_mps", kinematics.vx_mps},
        {"vy_mps", kinematics.vy_mps},
        {"vz_mps", kinematics.vz_mps},
        {"ax_mps2", kinematics.ax_mps2},
        {"ay_mps2", kinematics.ay_mps2},
        {"az_mps2", kinematics.az_mps2},
        {"timestamp_s", kinematics.timestamp_s},
    };
    j["radiation_pattern"] = {
        {"type", static_cast<int>(radiation_pattern.type)},
        {"vertical_beamwidth_deg", radiation_pattern.vertical_beamwidth_deg},
        {"horizontal_beamwidth_deg", radiation_pattern.horizontal_beamwidth_deg},
        {"steering_angle_deg", radiation_pattern.steering_angle_deg},
        {"user_pattern", radiation_pattern.user_pattern},
        {"pattern_file", radiation_pattern.pattern_file},
    };
    j["level_model"] = {
        {"type", static_cast<int>(level_model.type)},
        {"source_level_dB", level_model.source_level_dB},
        {"reference_frequency_hz", level_model.reference_frequency_hz},
    };
    j["signal_spec"] = nlohmann::json::parse(signal_spec.to_json(), nullptr, false);
    return j.dump();
}
SourceState SourceState::from_json(std::string_view json_text) noexcept {
    SourceState state;
    auto j = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return state;
    state.source_id = j.value("id", state.source_id);
    state.is_active = j.value("active", state.is_active);
    if (auto it = j.find("kinematics"); it != j.end() && it->is_object()) {
        state.kinematics.vx_mps = it->value("vx_mps", state.kinematics.vx_mps);
        state.kinematics.vy_mps = it->value("vy_mps", state.kinematics.vy_mps);
        state.kinematics.vz_mps = it->value("vz_mps", state.kinematics.vz_mps);
        state.kinematics.ax_mps2 = it->value("ax_mps2", state.kinematics.ax_mps2);
        state.kinematics.ay_mps2 = it->value("ay_mps2", state.kinematics.ay_mps2);
        state.kinematics.az_mps2 = it->value("az_mps2", state.kinematics.az_mps2);
        state.kinematics.timestamp_s = it->value("timestamp_s", state.kinematics.timestamp_s);
    }
    if (auto it = j.find("radiation_pattern"); it != j.end() && it->is_object()) {
        state.radiation_pattern.type = static_cast<RadiationPatternType>(
            it->value("type", static_cast<int>(state.radiation_pattern.type)));
        state.radiation_pattern.vertical_beamwidth_deg =
            it->value("vertical_beamwidth_deg", state.radiation_pattern.vertical_beamwidth_deg);
        state.radiation_pattern.horizontal_beamwidth_deg =
            it->value("horizontal_beamwidth_deg", state.radiation_pattern.horizontal_beamwidth_deg);
        state.radiation_pattern.steering_angle_deg =
            it->value("steering_angle_deg", state.radiation_pattern.steering_angle_deg);
        state.radiation_pattern.user_pattern = it->value("user_pattern", state.radiation_pattern.user_pattern);
        state.radiation_pattern.pattern_file = it->value("pattern_file", state.radiation_pattern.pattern_file);
    }
    if (auto it = j.find("level_model"); it != j.end() && it->is_object()) {
        state.level_model.type = static_cast<SourceLevelModelType>(
            it->value("type", static_cast<int>(state.level_model.type)));
        state.level_model.source_level_dB = it->value("source_level_dB", state.level_model.source_level_dB);
        state.level_model.reference_frequency_hz =
            it->value("reference_frequency_hz", state.level_model.reference_frequency_hz);
    }
    if (auto it = j.find("signal_spec"); it != j.end() && it->is_object()) {
        state.signal_spec = SourceSignalSpec::from_json(it->dump());
    }
    return state;
}

}} // namespace
