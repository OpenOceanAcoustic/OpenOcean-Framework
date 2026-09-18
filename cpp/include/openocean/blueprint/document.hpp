#pragma once
/// @file document.hpp
/// @brief Versioned Blueprint authoring document and semantic identity.

#include <cstddef>
#include <cstdint>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

#include "graph.hpp"
#include "openocean/base/result.hpp"
#include "openocean/simulation/contracts.hpp"

namespace openocean::blueprint {

inline constexpr std::string_view kBlueprintDocumentFormat = "openocean.blueprint_document";
inline constexpr std::uint32_t kBlueprintDocumentFormatVersion = 2;
inline constexpr std::size_t kDefaultMaxBlueprintDocumentBytes = 64U * 1024U * 1024U;

struct BlueprintDocument {
    std::string format = std::string(kBlueprintDocumentFormat);
    std::uint32_t format_version = kBlueprintDocumentFormatVersion;
    std::uint64_t revision = 0;
    std::string content_digest;
    Graph graph;
    simulation::SimulationSpec simulation;
    std::map<std::string, nlohmann::json> node_payloads;
    std::map<std::string, nlohmann::json> parameters;

    [[nodiscard]] Status validate(
        std::size_t max_document_bytes = kDefaultMaxBlueprintDocumentBytes) const;
    [[nodiscard]] Result<std::string> compute_content_digest() const;
    [[nodiscard]] Result<std::string> compute_execution_digest() const;
    [[nodiscard]] Result<std::string> node_configuration_digest(std::string_view node_id) const;
    [[nodiscard]] Status refresh_content_digest();
    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] nlohmann::json to_json_value() const;
    [[nodiscard]] static Result<BlueprintDocument> from_json_value(
        const nlohmann::json& value,
        std::size_t max_document_bytes = kDefaultMaxBlueprintDocumentBytes);

    [[nodiscard]] static Result<BlueprintDocument> from_graph(Graph graph);
    [[nodiscard]] static Result<BlueprintDocument> from_json(
        std::string_view json_text,
        std::size_t max_document_bytes = kDefaultMaxBlueprintDocumentBytes);
};

}  // namespace openocean::blueprint
