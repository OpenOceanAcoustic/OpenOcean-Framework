/// @file receiver_state.cpp — Receiver 系列实现（M01 数据契约重整）。
#include "openocean/acoustics/receiver/receiver_state.hpp"
#include <sstream>

namespace openocean { namespace acoustics {

bool HydrophoneElement::operator==(const HydrophoneElement& r) const noexcept { return position==r.position && sensitivity_dB==r.sensitivity_dB && phase_offset_deg==r.phase_offset_deg && is_active==r.is_active; }
bool ArrayGeometry::operator==(const ArrayGeometry& r) const noexcept { return type==r.type && elements==r.elements && heading_deg==r.heading_deg && depth_m==r.depth_m && aperture_m==r.aperture_m && metadata==r.metadata; }
bool ReceiverDirectivityPattern::operator==(const ReceiverDirectivityPattern& r) const noexcept { return horizontal_beamwidth_deg==r.horizontal_beamwidth_deg && vertical_beamwidth_deg==r.vertical_beamwidth_deg && steering_azimuth_deg==r.steering_azimuth_deg && steering_elevation_deg==r.steering_elevation_deg && directivity_index_dB==r.directivity_index_dB && pattern_table==r.pattern_table; }
bool ReceiverState::operator==(const ReceiverState& r) const noexcept { return receiver_id==r.receiver_id && position==r.position && array==r.array && directivity==r.directivity && self_noise_dB==r.self_noise_dB && sampling_rate_hz==r.sampling_rate_hz && metadata==r.metadata; }

std::string ArrayGeometry::to_json() const { std::ostringstream o; o<<"{\"type\":"<<static_cast<int>(type)<<",\"count\":"<<elements.size()<<",\"depth\":"<<depth_m<<"}"; return o.str(); }
ArrayGeometry ArrayGeometry::from_json(std::string_view) noexcept { return {}; }
std::string ReceiverState::to_json() const { std::ostringstream o; o<<"{\"id\":\""<<receiver_id<<"\",\"self_noise\":"<<self_noise_dB<<",\"fs\":"<<sampling_rate_hz<<"}"; return o.str(); }
ReceiverState ReceiverState::from_json(std::string_view) noexcept { return {}; }

}} // namespace
