#pragma once
#include <nlohmann/json.hpp>

#include "openocean/app/openocean_engine.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] Result<blueprint::Graph> parse_graph_json(std::string_view graph_json);
[[nodiscard]] Result<Json> payload_to_json(const runtime::RunContext::DataPayload& payload);
[[nodiscard]] std::unordered_map<std::string, runtime::RunContext::DataPayload> runtime_payloads(
    const blueprint::BlueprintDocument& document);
}  // namespace openocean::app::engine
