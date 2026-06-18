/// @file environment_state.cpp — EnvironmentState 实现（M01 数据契约重整）。
#include "openocean/acoustics/environment/environment_state.hpp"
#include <nlohmann/json.hpp>

namespace openocean { namespace acoustics {
bool EnvironmentState::operator==(const EnvironmentState& r) const noexcept {
    return ssp==r.ssp && sound_speed_field==r.sound_speed_field && bathymetry_grid==r.bathymetry_grid
        && seabed==r.seabed && temperature_field==r.temperature_field && salinity_field==r.salinity_field
        && sea_surface_roughness_m==r.sea_surface_roughness_m && wind_speed_mps==r.wind_speed_mps
        && dimension==r.dimension && data_source==r.data_source && metadata==r.metadata;
}
std::string EnvironmentState::to_json() const {
    nlohmann::json j;
    j["dim"] = static_cast<int>(dimension);
    j["wind"] = wind_speed_mps;
    j["roughness"] = sea_surface_roughness_m;
    j["data_source"] = data_source;
    return j.dump();
}
EnvironmentState EnvironmentState::from_json(std::string_view json_text) noexcept {
    EnvironmentState state;
    auto j = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return state;
    state.dimension = static_cast<EnvironmentDimension>(
        j.value("dim", static_cast<int>(state.dimension)));
    state.wind_speed_mps = j.value("wind", state.wind_speed_mps);
    state.sea_surface_roughness_m = j.value("roughness", state.sea_surface_roughness_m);
    state.data_source = j.value("data_source", state.data_source);
    return state;
}
}} // namespace
