/// @file receiver_state.cpp — Receiver 系列实现（M01 数据契约重整）。
#include "openocean/acoustics/receiver/receiver_state.hpp"
#include <nlohmann/json.hpp>

namespace openocean { namespace acoustics {

bool HydrophoneElement::operator==(const HydrophoneElement& r) const noexcept { return position==r.position && sensitivity_dB==r.sensitivity_dB && phase_offset_deg==r.phase_offset_deg && is_active==r.is_active; }
bool ArrayGeometry::operator==(const ArrayGeometry& r) const noexcept { return type==r.type && elements==r.elements && heading_deg==r.heading_deg && depth_m==r.depth_m && aperture_m==r.aperture_m && metadata==r.metadata; }
bool ReceiverDirectivityPattern::operator==(const ReceiverDirectivityPattern& r) const noexcept { return horizontal_beamwidth_deg==r.horizontal_beamwidth_deg && vertical_beamwidth_deg==r.vertical_beamwidth_deg && steering_azimuth_deg==r.steering_azimuth_deg && steering_elevation_deg==r.steering_elevation_deg && directivity_index_dB==r.directivity_index_dB && pattern_table==r.pattern_table; }
bool ReceiverState::operator==(const ReceiverState& r) const noexcept { return receiver_id==r.receiver_id && position==r.position && array==r.array && directivity==r.directivity && self_noise_dB==r.self_noise_dB && sampling_rate_hz==r.sampling_rate_hz && metadata==r.metadata; }

std::string ArrayGeometry::to_json() const {
    nlohmann::json j;
    j["type"] = static_cast<int>(type);
    j["count"] = elements.size();
    j["heading_deg"] = heading_deg;
    j["depth"] = depth_m;
    j["aperture_m"] = aperture_m;
    return j.dump();
}
ArrayGeometry ArrayGeometry::from_json(std::string_view json_text) noexcept {
    ArrayGeometry geometry;
    auto j = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return geometry;
    geometry.type = static_cast<ArrayType>(j.value("type", static_cast<int>(geometry.type)));
    geometry.heading_deg = j.value("heading_deg", geometry.heading_deg);
    geometry.depth_m = j.value("depth", geometry.depth_m);
    geometry.aperture_m = j.value("aperture_m", geometry.aperture_m);
    geometry.elements.resize(j.value("count", geometry.elements.size()));
    return geometry;
}
std::string ReceiverState::to_json() const {
    nlohmann::json j;
    j["id"] = receiver_id;
    j["self_noise"] = self_noise_dB;
    j["fs"] = sampling_rate_hz;
    j["array"] = nlohmann::json::parse(array.to_json(), nullptr, false);
    j["directivity"] = {
        {"horizontal_beamwidth_deg", directivity.horizontal_beamwidth_deg},
        {"vertical_beamwidth_deg", directivity.vertical_beamwidth_deg},
        {"steering_azimuth_deg", directivity.steering_azimuth_deg},
        {"steering_elevation_deg", directivity.steering_elevation_deg},
        {"directivity_index_dB", directivity.directivity_index_dB},
        {"pattern_table", directivity.pattern_table},
    };
    return j.dump();
}
ReceiverState ReceiverState::from_json(std::string_view json_text) noexcept {
    ReceiverState state;
    auto j = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return state;
    state.receiver_id = j.value("id", state.receiver_id);
    state.self_noise_dB = j.value("self_noise", state.self_noise_dB);
    state.sampling_rate_hz = j.value("fs", state.sampling_rate_hz);
    if (auto it = j.find("array"); it != j.end() && it->is_object()) {
        state.array = ArrayGeometry::from_json(it->dump());
    }
    if (auto it = j.find("directivity"); it != j.end() && it->is_object()) {
        state.directivity.horizontal_beamwidth_deg =
            it->value("horizontal_beamwidth_deg", state.directivity.horizontal_beamwidth_deg);
        state.directivity.vertical_beamwidth_deg =
            it->value("vertical_beamwidth_deg", state.directivity.vertical_beamwidth_deg);
        state.directivity.steering_azimuth_deg =
            it->value("steering_azimuth_deg", state.directivity.steering_azimuth_deg);
        state.directivity.steering_elevation_deg =
            it->value("steering_elevation_deg", state.directivity.steering_elevation_deg);
        state.directivity.directivity_index_dB =
            it->value("directivity_index_dB", state.directivity.directivity_index_dB);
        state.directivity.pattern_table = it->value("pattern_table", state.directivity.pattern_table);
    }
    return state;
}

}} // namespace
