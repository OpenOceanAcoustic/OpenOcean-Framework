#include "document.hpp"

#include <exception>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <unordered_map>

#include "diagnostics.hpp"
#include "openocean/blueprint/document.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/runtime/run_context.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] Result<blueprint::Graph> parse_graph_json(std::string_view graph_json) try {
    auto parsed = Json::parse(graph_json, nullptr, false);
    if (!parsed.is_object()) {
        return Result<blueprint::Graph>::Error(
            app_status(ErrorCode::kJsonSyntax, "graph JSON must be a JSON object", "graph_json",
                       "Send a serialized Blueprint Graph object."));
    }
    if (!parsed.contains("id") && parsed.contains("graph_id")) {
        parsed["id"] = parsed.value("graph_id", std::string{});
    }
    return Result<blueprint::Graph>::Ok(blueprint::Graph::from_json(parsed.dump()));
} catch (const std::exception& error) {
    return Result<blueprint::Graph>::Error(app_status(ErrorCode::kParseError, error.what(),
                                                      "graph_json",
                                                      "Correct the malformed graph field type."));
} catch (...) {
    return Result<blueprint::Graph>::Error(app_status(ErrorCode::kParseError, "invalid graph input",
                                                      "graph_json",
                                                      "Provide a valid graph document."));
}

[[nodiscard]] Json payload_to_json(const runtime::RunContext::DataPayload& payload) {
    const auto text = std::string(payload.begin(), payload.end());
    auto parsed = Json::parse(text, nullptr, false);
    return parsed.is_discarded() ? Json::object() : parsed;
}

[[nodiscard]] std::unordered_map<std::string, runtime::RunContext::DataPayload> runtime_payloads(
    const blueprint::BlueprintDocument& document) {
    std::unordered_map<std::string, runtime::RunContext::DataPayload> out;
    out.reserve(document.node_payloads.size());
    for (const auto& [node_id, payload] : document.node_payloads) {
        const auto text = payload.dump();
        out.emplace(node_id, runtime::RunContext::DataPayload(text.begin(), text.end()));
    }
    return out;
}
}  // namespace openocean::app::engine
