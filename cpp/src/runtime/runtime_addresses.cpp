#include "openocean/runtime/runtime_addresses.hpp"

#include <nlohmann/json.hpp>
#include <stdexcept>

#include "openocean/identity/semantic_value.hpp"
namespace openocean::runtime {
std::string context_component_identity(std::string_view domain,
                                       std::initializer_list<std::string_view> components) {
    nlohmann::json values = nlohmann::json::array();
    for (const auto component : components) values.push_back(std::string(component));
    auto digest = identity::fingerprint_value(domain, values);
    if (!digest.ok()) throw std::invalid_argument(digest.status().message());
    return digest.value().to_hex();
}
void to_json(nlohmann::json& json, const ContextAddress& address) {
    json = nlohmann::json::array();
    for (const auto& segment : address.segments())
        json.push_back({{"kind", to_string(segment.kind)}, {"value", segment.value}});
}
void from_json(const nlohmann::json& json, ContextAddress& address) {
    if (!json.is_array() || json.size() > ContextAddress::kMaxDepth)
        throw std::invalid_argument("Invalid context address segments");
    std::vector<ContextSegment> segments;
    for (const auto& item : json) {
        auto kind = static_cast<ContextSegmentKind>(255);
        for (auto candidate :
             {ContextSegmentKind::kRoot, ContextSegmentKind::kEvent, ContextSegmentKind::kCallFrame,
              ContextSegmentKind::kBranch, ContextSegmentKind::kLoopIteration,
              ContextSegmentKind::kNodeActivation})
            if (item.at("kind") == to_string(candidate)) kind = candidate;
        if (kind == static_cast<ContextSegmentKind>(255))
            throw std::invalid_argument("Unknown context segment kind");
        segments.push_back({kind, item.at("value").get<std::string>()});
    }
    auto parsed = ContextAddress::from_segments(std::move(segments));
    if (!parsed.ok()) throw std::invalid_argument(parsed.status().message());
    address = std::move(parsed).value();
}
std::string ExecutorKey::diagnostic_text() const {
    return nlohmann::json{{"plugin_id", plugin_id.value()},
                          {"plugin_version", plugin_version.value()},
                          {"manifest_node_id", manifest_node_id.value()}}
        .dump();
}
void to_json(nlohmann::json& json, const DataAddress& address) {
    json = {{"context", address.context},
            {"node_id", address.endpoint.node_id.value()},
            {"pin_id", address.endpoint.pin_id.value()},
            {"schema_id", address.schema_id.value()},
            {"type_id", address.type_id.value()}};
}
void from_json(const nlohmann::json& json, DataAddress& address) {
    json.at("context").get_to(address.context);
    address.endpoint = {contracts::NodeId(json.at("node_id").get<std::string>()),
                        contracts::PinId(json.at("pin_id").get<std::string>())};
    address.schema_id = contracts::SchemaId(json.at("schema_id").get<std::string>());
    address.type_id = contracts::TypeId(json.at("type_id").get<std::string>());
    if (!address.valid()) throw std::invalid_argument("Incomplete data address");
}
void to_json(nlohmann::json& json, const StateAddress& address) {
    json = {{"run_id", address.run_id.value()},
            {"instance", address.instance},
            {"state_id", address.state_id.value()}};
}
void from_json(const nlohmann::json& json, StateAddress& address) {
    json.at("instance").get_to(address.instance);
    address.run_id = contracts::RunId(json.at("run_id").get<std::string>());
    address.state_id = contracts::StateId(json.at("state_id").get<std::string>());
    if (address.run_id.empty() || address.state_id.empty())
        throw std::invalid_argument("Incomplete state address");
}
}  // namespace openocean::runtime
