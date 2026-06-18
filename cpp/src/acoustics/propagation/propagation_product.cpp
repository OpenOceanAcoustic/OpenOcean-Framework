/// @file propagation_product.cpp — PropagationProduct 实现（M01 数据契约重整）。
#include "openocean/acoustics/propagation/propagation_product.hpp"
#include <nlohmann/json.hpp>

namespace openocean { namespace acoustics {

bool PropagationProduct::operator==(const PropagationProduct& r) const noexcept {
    return capabilities==r.capabilities && arrival_set==r.arrival_set && impulse_response==r.impulse_response
        && pressure_field==r.pressure_field && particle_velocity==r.particle_velocity
        && transfer_function==r.transfer_function && transmission_loss==r.transmission_loss
        && center_frequency_hz==r.center_frequency_hz && bandwidth_hz==r.bandwidth_hz && metadata==r.metadata;
}
std::string PropagationProduct::to_json() const {
    nlohmann::json j;
    j["caps"] = static_cast<std::uint32_t>(capabilities);
    j["center_frequency_hz"] = center_frequency_hz;
    j["bandwidth_hz"] = bandwidth_hz;
    return j.dump();
}
PropagationProduct PropagationProduct::from_json(std::string_view json_text) noexcept {
    PropagationProduct product;
    auto j = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return product;
    product.capabilities = static_cast<Capability>(
        j.value("caps", static_cast<std::uint32_t>(product.capabilities)));
    product.center_frequency_hz = j.value("center_frequency_hz", j.value("freq", product.center_frequency_hz));
    product.bandwidth_hz = j.value("bandwidth_hz", product.bandwidth_hz);
    return product;
}
std::string PropagationRequest::to_json() const {
    nlohmann::json j;
    j["freq_start"] = start_frequency_hz;
    j["freq_end"] = end_frequency_hz;
    j["caps"] = static_cast<std::uint32_t>(required_capabilities);
    j["max_rays"] = max_rays;
    j["max_modes"] = max_modes;
    return j.dump();
}
PropagationRequest PropagationRequest::from_json(std::string_view json_text) noexcept {
    PropagationRequest request;
    auto j = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return request;
    request.start_frequency_hz = j.value("freq_start", request.start_frequency_hz);
    request.end_frequency_hz = j.value("freq_end", request.end_frequency_hz);
    request.required_capabilities = static_cast<Capability>(
        j.value("caps", static_cast<std::uint32_t>(request.required_capabilities)));
    request.max_rays = j.value("max_rays", request.max_rays);
    request.max_modes = j.value("max_modes", request.max_modes);
    return request;
}

}} // namespace
