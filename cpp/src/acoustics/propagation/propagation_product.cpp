/// @file propagation_product.cpp — PropagationProduct 实现（M01 数据契约重整）。
#include "openocean/acoustics/propagation/propagation_product.hpp"
#include <sstream>

namespace openocean { namespace acoustics {

bool PropagationProduct::operator==(const PropagationProduct& r) const noexcept {
    return capabilities==r.capabilities && arrival_set==r.arrival_set && impulse_response==r.impulse_response
        && pressure_field==r.pressure_field && particle_velocity==r.particle_velocity
        && transfer_function==r.transfer_function && transmission_loss==r.transmission_loss
        && center_frequency_hz==r.center_frequency_hz && bandwidth_hz==r.bandwidth_hz && metadata==r.metadata;
}
std::string PropagationProduct::to_json() const {
    std::ostringstream o; o<<"{\"caps\":"<<static_cast<std::uint32_t>(capabilities)<<",\"freq\":"<<center_frequency_hz<<"}"; return o.str();
}
PropagationProduct PropagationProduct::from_json(std::string_view) noexcept { return {}; }
std::string PropagationRequest::to_json() const {
    std::ostringstream o; o<<"{\"freq_start\":"<<start_frequency_hz<<",\"freq_end\":"<<end_frequency_hz<<",\"caps\":"<<static_cast<std::uint32_t>(required_capabilities)<<"}"; return o.str();
}
PropagationRequest PropagationRequest::from_json(std::string_view) noexcept { return {}; }

}} // namespace
