#pragma once
/// @file seabed_spec.hpp
/// @brief SeabedSpec — 海底沉积物参数（M01）。
#include <cstdint>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace openocean { namespace acoustics {

struct SeabedLayer {
    double thickness_m=0.0, cp_mps=1500.0, cs_mps=0.0, density_kgm3=1000.0;
    double cp_attenuation_dB_per_wavelength=0.0, cs_attenuation_dB_per_wavelength=0.0;
    [[nodiscard]] bool is_fluid() const noexcept { return cs_mps==0.0; }
    bool operator==(const SeabedLayer&r)const noexcept{return thickness_m==r.thickness_m&&cp_mps==r.cp_mps&&cs_mps==r.cs_mps&&density_kgm3==r.density_kgm3&&cp_attenuation_dB_per_wavelength==r.cp_attenuation_dB_per_wavelength&&cs_attenuation_dB_per_wavelength==r.cs_attenuation_dB_per_wavelength;}
};

class SeabedSpec {
public:
    SeabedSpec()=default;
    void add_layer(const SeabedLayer& layer);
    [[nodiscard]] static SeabedSpec fluid_halfspace(double cp_mps, double density_kgm3) noexcept;
    [[nodiscard]] std::size_t layer_count() const noexcept { return layers_.size(); }
    [[nodiscard]] bool empty() const noexcept { return layers_.empty(); }
    [[nodiscard]] const SeabedLayer& operator[](std::size_t i) const noexcept { return layers_[i]; }
    [[nodiscard]] const std::vector<SeabedLayer>& layers() const noexcept { return layers_; }
    [[nodiscard]] double sediment_thickness_m() const noexcept;
    bool operator==(const SeabedSpec&r)const noexcept{return layers_==r.layers_;}
    bool operator!=(const SeabedSpec&r)const noexcept{return !(*this==r);}
    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] static SeabedSpec from_json(std::string_view json) noexcept;
private:
    std::vector<SeabedLayer> layers_;
};

}} // namespace
