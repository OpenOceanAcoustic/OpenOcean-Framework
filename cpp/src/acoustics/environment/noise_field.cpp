/// @file noise_field.cpp — NoiseField 实现（M01 数据契约重整）。
#include "openocean/acoustics/environment/noise_field.hpp"
#include <nlohmann/json.hpp>
namespace openocean { namespace acoustics {

bool NoiseComponent::operator==(const NoiseComponent& r) const noexcept { return type==r.type && level_dB==r.level_dB && center_frequency_hz==r.center_frequency_hz && spatial_distribution==r.spatial_distribution && params==r.params; }
bool NoiseField::operator==(const NoiseField& r) const noexcept { return components==r.components && total_level_dB==r.total_level_dB && center_frequency_hz==r.center_frequency_hz && bandwidth_hz==r.bandwidth_hz && metadata==r.metadata; }
void NoiseField::add_component(const NoiseComponent& c) { components.push_back(c); }
std::string NoiseField::to_json() const {
    nlohmann::json j;
    j["total_db"] = total_level_dB;
    j["center_frequency_hz"] = center_frequency_hz;
    j["bandwidth_hz"] = bandwidth_hz;
    j["components"] = nlohmann::json::array();
    for (const auto& component : components) {
        j["components"].push_back({
            {"type", static_cast<int>(component.type)},
            {"level_dB", component.level_dB},
            {"center_frequency_hz", component.center_frequency_hz},
        });
    }
    return j.dump();
}
NoiseField NoiseField::from_json(std::string_view json_text) noexcept {
    NoiseField field;
    auto j = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return field;
    field.total_level_dB = j.value("total_db", field.total_level_dB);
    field.center_frequency_hz = j.value("center_frequency_hz", field.center_frequency_hz);
    field.bandwidth_hz = j.value("bandwidth_hz", field.bandwidth_hz);
    if (auto it = j.find("components"); it != j.end()) {
        if (it->is_array()) {
            for (const auto& item : *it) {
                if (!item.is_object()) continue;
                NoiseComponent component;
                component.type = static_cast<NoiseSourceType>(
                    item.value("type", static_cast<int>(component.type)));
                component.level_dB = item.value("level_dB", component.level_dB);
                component.center_frequency_hz =
                    item.value("center_frequency_hz", component.center_frequency_hz);
                field.components.push_back(component);
            }
        } else if (it->is_number_unsigned()) {
            field.components.resize(it->get<std::size_t>());
        }
    }
    return field;
}

}} // namespace
