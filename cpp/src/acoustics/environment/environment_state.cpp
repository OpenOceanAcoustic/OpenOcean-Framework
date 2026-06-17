/// @file environment_state.cpp — EnvironmentState 实现（M01 数据契约重整）。
#include "openocean/acoustics/environment/environment_state.hpp"
#include <sstream>

namespace openocean { namespace acoustics {
bool EnvironmentState::operator==(const EnvironmentState& r) const noexcept {
    return ssp==r.ssp && sound_speed_field==r.sound_speed_field && bathymetry_grid==r.bathymetry_grid
        && seabed==r.seabed && temperature_field==r.temperature_field && salinity_field==r.salinity_field
        && sea_surface_roughness_m==r.sea_surface_roughness_m && wind_speed_mps==r.wind_speed_mps
        && dimension==r.dimension && data_source==r.data_source && metadata==r.metadata;
}
std::string EnvironmentState::to_json() const {
    std::ostringstream o; o<<"{\"dim\":"<<static_cast<int>(dimension)<<",\"wind\":"<<wind_speed_mps<<",\"roughness\":"<<sea_surface_roughness_m<<"}"; return o.str();
}
EnvironmentState EnvironmentState::from_json(std::string_view) noexcept { return {}; }
}} // namespace
