/// @file seabed_spec.cpp — SeabedSpec 实现（M01）。
#include "openocean/acoustics/environment/seabed_spec.hpp"
#include <cmath>
#include <cstring>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace openocean { namespace acoustics {

void SeabedSpec::add_layer(const SeabedLayer& l) {
    if (l.cp_mps<=0.0||l.density_kgm3<=0.0||l.cs_mps<0.0) return;
    if (l.cp_attenuation_dB_per_wavelength<0.0||l.cs_attenuation_dB_per_wavelength<0.0) return;
    layers_.push_back(l);
}
SeabedSpec SeabedSpec::fluid_halfspace(double cp, double rho) noexcept {
    SeabedSpec s; SeabedLayer l{}; l.thickness_m=std::numeric_limits<double>::infinity();
    l.cp_mps=cp; l.density_kgm3=rho; s.layers_.push_back(l); return s;
}
double SeabedSpec::sediment_thickness_m() const noexcept {
    double t=0; for(auto&l:layers_){if(std::isinf(l.thickness_m))break;t+=l.thickness_m;} return t;
}
std::string SeabedSpec::to_json() const {
    std::ostringstream oss; oss<<"{\"layers\":[";
    for(std::size_t i=0;i<layers_.size();++i){if(i)oss<<",";auto&l=layers_[i];
    oss<<"{\"thickness\":"<<l.thickness_m<<",\"cp\":"<<l.cp_mps<<",\"cs\":"<<l.cs_mps<<",\"density\":"<<l.density_kgm3<<",\"cp_att\":"<<l.cp_attenuation_dB_per_wavelength<<",\"cs_att\":"<<l.cs_attenuation_dB_per_wavelength<<"}";}
    oss<<"]}"; return oss.str();
}
SeabedSpec SeabedSpec::from_json(std::string_view json) noexcept {
    SeabedSpec s; auto p=json.find("\"layers\":["); if(p==std::string_view::npos) return s;
    p+=10;
    while(p<json.size()&&json[p]!=']'){if(json[p]=='{'){SeabedLayer l{};auto e=json.find('}',p);
    if(e!=std::string_view::npos){auto f=[&](const char*k,double&o){auto kp=json.find(k,p);if(kp<e&&kp!=std::string_view::npos)try{o=std::stod(std::string(json.substr(kp+strlen(k)+1)));}catch(...){}};
    f("\"thickness\":",l.thickness_m);f("\"cp\":",l.cp_mps);f("\"cs\":",l.cs_mps);f("\"density\":",l.density_kgm3);f("\"cp_att\":",l.cp_attenuation_dB_per_wavelength);f("\"cs_att\":",l.cs_attenuation_dB_per_wavelength);
    s.add_layer(l);}p=e+1;}else ++p;}
    return s;
}

}} // namespace
