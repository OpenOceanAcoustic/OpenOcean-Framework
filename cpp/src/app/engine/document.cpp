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
#include "openocean/io/json.hpp"
#include "openocean/runtime/run_context.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] Result<blueprint::Graph> parse_graph_json(std::string_view text) {
    auto parsed = io::parse_json(text);
    if (!parsed.ok()) {
        return Result<blueprint::Graph>::Error(Status::Error(
            ErrorCode::kJsonSyntax, parsed.status().message(), "app.authoring", {}, {},
            "graph_json", "Provide a valid Blueprint graph JSON object."));
    }
    auto graph = blueprint::Graph::from_json_value(parsed.value());
    if (!graph.ok()) {
        return Result<blueprint::Graph>::Error(Status::Error(
            graph.status().code(), graph.status().message(), "app.authoring", {}, {},
            "graph_json", graph.status().suggestion()));
    }
    return graph;
}

[[nodiscard]] Result<Json> payload_to_json(const runtime::RunContext::DataPayload& payload) {
    auto value = io::parse_json(
        std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size()));
    if (!value.ok()) return Result<Json>::Error(value.status());
    return Result<Json>::Ok(value.value());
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
