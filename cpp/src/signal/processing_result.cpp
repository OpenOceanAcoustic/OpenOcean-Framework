/// @file processing_result.cpp — ProcessingResult 实现。
#include "openocean/signal/processing_result.hpp"
#include <nlohmann/json.hpp>
namespace openocean { namespace signal {
bool ResultArtifact::operator==(const ResultArtifact& r) const noexcept { return type==r.type && uri==r.uri && mime_type==r.mime_type && binary_data==r.binary_data && metadata==r.metadata; }
bool ProcessingResult::operator==(const ProcessingResult& r) const noexcept { return success==r.success && error_message==r.error_message && output_data==r.output_data && artifacts==r.artifacts && metadata==r.metadata; }
std::string ResultArtifact::to_json() const {
    nlohmann::json j;
    j["type"] = static_cast<int>(type);
    j["uri"] = uri;
    j["mime_type"] = mime_type;
    j["binary_data"] = binary_data;
    return j.dump();
}
ResultArtifact ResultArtifact::from_json(std::string_view json_text) noexcept {
    ResultArtifact artifact;
    auto j = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return artifact;
    artifact.type = static_cast<ArtifactType>(j.value("type", static_cast<int>(artifact.type)));
    artifact.uri = j.value("uri", artifact.uri);
    artifact.mime_type = j.value("mime_type", artifact.mime_type);
    artifact.binary_data = j.value("binary_data", artifact.binary_data);
    return artifact;
}
std::string ProcessingResult::to_json() const {
    nlohmann::json j;
    j["ok"] = success;
    j["error_message"] = error_message;
    j["artifacts"] = nlohmann::json::array();
    for (const auto& artifact : artifacts) {
        j["artifacts"].push_back(nlohmann::json::parse(artifact.to_json(), nullptr, false));
    }
    return j.dump();
}
ProcessingResult ProcessingResult::from_json(std::string_view json_text) noexcept {
    ProcessingResult result;
    auto j = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return result;
    result.success = j.value("ok", result.success);
    result.error_message = j.value("error_message", result.error_message);
    if (auto it = j.find("artifacts"); it != j.end()) {
        if (it->is_array()) {
            for (const auto& item : *it) {
                if (item.is_object()) result.artifacts.push_back(ResultArtifact::from_json(item.dump()));
            }
        } else if (it->is_number_unsigned()) {
            result.artifacts.resize(it->get<std::size_t>());
        }
    }
    return result;
}
}} // namespace
