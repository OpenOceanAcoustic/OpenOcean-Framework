#include "openocean/blueprint/document.hpp"

#include <limits>
#include <utility>

#include "openocean/cache/fingerprint.hpp"
#include "openocean/io/json.hpp"

namespace openocean::blueprint {

namespace {

using Json = nlohmann::json;

[[nodiscard]] Status document_error(ErrorCode code, std::string message, std::string field_path,
                                    std::string suggestion) {
    return Status::Error(code, std::move(message), "blueprint.document", {}, {},
                         std::move(field_path), std::move(suggestion));
}

[[nodiscard]] bool contains_nul(const Json& value) {
    if (value.is_string()) {
        return value.get_ref<const std::string&>().find('\0') != std::string::npos;
    }
    if (value.is_array()) {
        for (const auto& item : value) {
            if (contains_nul(item)) return true;
        }
    }
    if (value.is_object()) {
        for (auto it = value.begin(); it != value.end(); ++it) {
            if (it.key().find('\0') != std::string::npos || contains_nul(it.value())) return true;
        }
    }
    return false;
}

[[nodiscard]] Json payload_map_json(const std::map<std::string, Json>& values) {
    Json out = Json::object();
    for (const auto& [key, value] : values) out[key] = value;
    return out;
}

[[nodiscard]] Json semantic_json(const BlueprintDocument& document) {
    return Json{
        {"format", document.format},
        {"format_version", document.format_version},
        {"graph", document.graph},
        {"simulation", document.simulation},
        {"node_payloads", payload_map_json(document.node_payloads)},
        {"parameters", payload_map_json(document.parameters)},
    };
}

[[nodiscard]] Node execution_node(Node node) {
    node.display_name.clear();
    node.metadata = {};
    for (auto& pin : node.inputs) pin.display_name.clear();
    for (auto& pin : node.outputs) pin.display_name.clear();
    return node;
}

[[nodiscard]] Json execution_semantic_json(const BlueprintDocument& document) {
    Graph graph = document.graph;
    graph.metadata = {};
    graph.subgraphs.clear();
    for (auto& node : graph.nodes) node = execution_node(std::move(node));
    return Json{
        {"format", document.format},
        {"format_version", document.format_version},
        {"graph", std::move(graph)},
        {"simulation", document.simulation},
        {"node_payloads", payload_map_json(document.node_payloads)},
        {"parameters", payload_map_json(document.parameters)},
    };
}

[[nodiscard]] Json legacy_v1_semantic_json(const BlueprintDocument& document) {
    return Json{
        {"format", document.format},
        {"format_version", 1},
        {"graph", document.graph},
        {"node_payloads", payload_map_json(document.node_payloads)},
        {"parameters", payload_map_json(document.parameters)},
    };
}

[[nodiscard]] Json serialized_json(const BlueprintDocument& document) {
    auto out = semantic_json(document);
    out["revision"] = document.revision;
    out["content_digest"] = document.content_digest;
    return out;
}

[[nodiscard]] Status validate_graph(const Graph& graph) {
    const auto validation = graph.validate();
    if (validation.ok()) return Status::Ok();
    const auto& diagnostic = validation.diagnostics.front();
    return Status::Error(ErrorCode::kSchemaViolation, diagnostic.message, "blueprint.document",
                         diagnostic.node_id, diagnostic.pin_id, "graph." + diagnostic.field_path,
                         diagnostic.suggestion);
}

}  // namespace

Status BlueprintDocument::validate(std::size_t max_document_bytes) const {
    if (format != kBlueprintDocumentFormat) {
        return document_error(ErrorCode::kSchemaViolation, "unsupported Blueprint document format",
                              "format", "Use openocean.blueprint_document.");
    }
    if (format_version != kBlueprintDocumentFormatVersion) {
        return document_error(ErrorCode::kSchemaViolation,
                              "unsupported Blueprint document format version", "format_version",
                              "Migrate the document to format_version 2.");
    }
    auto graph_status = validate_graph(graph);
    if (!graph_status.ok()) return graph_status;
    auto simulation_status = simulation.validate();
    if (!simulation_status.ok()) return simulation_status;

    for (const auto& [node_id, payload] : node_payloads) {
        if (graph.find_node(node_id) == nullptr) {
            return document_error(ErrorCode::kSchemaViolation,
                                  "Blueprint document payload references a missing node",
                                  "node_payloads." + node_id,
                                  "Remove the orphan payload or add the referenced node.");
        }
        if (payload.dump().size() > max_document_bytes) {
            return document_error(ErrorCode::kResourceExhausted,
                                  "Blueprint node payload exceeds the document byte budget",
                                  "node_payloads." + node_id,
                                  "Move large data into an artifact and keep only its descriptor.");
        }
    }

    const auto encoded = serialized_json(*this);
    if (contains_nul(encoded)) {
        return document_error(ErrorCode::kInvalidArgument, "Blueprint document contains a NUL byte",
                              "document",
                              "Remove embedded NUL bytes from ids, keys and string values.");
    }
    if (encoded.dump().size() > max_document_bytes) {
        return document_error(ErrorCode::kResourceExhausted,
                              "Blueprint document exceeds the byte budget", "document",
                              "Keep control payloads small and move bulk data into artifacts.");
    }
    return Status::Ok();
}

Result<std::string> BlueprintDocument::compute_content_digest() const {
    cache::FingerprintBuilder builder;
    auto status = builder.feed_json("blueprint_document", semantic_json(*this));
    if (!status.ok()) return Result<std::string>::Error(std::move(status));
    auto fingerprint = builder.finalize_checked();
    if (fingerprint.is_error()) return Result<std::string>::Error(fingerprint.status());
    return Result<std::string>::Ok("xxh256:" + fingerprint.value().to_hex());
}

Result<std::string> BlueprintDocument::compute_execution_digest() const {
    cache::FingerprintBuilder builder;
    auto status = builder.feed_json("blueprint_execution", execution_semantic_json(*this));
    if (!status.ok()) return Result<std::string>::Error(std::move(status));
    auto fingerprint = builder.finalize_checked();
    if (fingerprint.is_error()) return Result<std::string>::Error(fingerprint.status());
    return Result<std::string>::Ok("xxh256:" + fingerprint.value().to_hex());
}

Result<std::string> BlueprintDocument::node_configuration_digest(std::string_view node_id) const {
    const auto* node = graph.find_node(node_id);
    if (node == nullptr) {
        return Result<std::string>::Error(
            document_error(ErrorCode::kPluginNotFound,
                           "Blueprint node configuration digest references a missing node",
                           "graph.nodes." + std::string(node_id),
                           "Compute configuration identity only for nodes in the document graph."));
    }
    Json configuration{
        {"node", execution_node(*node)},
        {"payload", nullptr},
        {"parameters", payload_map_json(parameters)},
    };
    if (auto it = node_payloads.find(std::string(node_id)); it != node_payloads.end()) {
        configuration["payload"] = it->second;
    }
    cache::FingerprintBuilder builder;
    auto status = builder.feed_json("blueprint_node_configuration", configuration);
    if (!status.ok()) return Result<std::string>::Error(std::move(status));
    auto fingerprint = builder.finalize_checked();
    if (fingerprint.is_error()) return Result<std::string>::Error(fingerprint.status());
    return Result<std::string>::Ok("xxh256:" + fingerprint.value().to_hex());
}

Status BlueprintDocument::refresh_content_digest() {
    auto digest = compute_content_digest();
    if (digest.is_error()) return digest.status();
    content_digest = std::move(digest).value();
    return Status::Ok();
}

nlohmann::json BlueprintDocument::to_json_value() const { return serialized_json(*this); }
std::string BlueprintDocument::to_json() const { return to_json_value().dump(); }

Result<BlueprintDocument> BlueprintDocument::from_graph(Graph graph) {
    BlueprintDocument document;
    document.graph = std::move(graph);
    auto status = document.validate();
    if (!status.ok()) return Result<BlueprintDocument>::Error(std::move(status));
    status = document.refresh_content_digest();
    if (!status.ok()) return Result<BlueprintDocument>::Error(std::move(status));
    return Result<BlueprintDocument>::Ok(std::move(document));
}

Result<BlueprintDocument> BlueprintDocument::from_json(std::string_view json_text,
                                                       std::size_t max_document_bytes) {
    if (json_text.size() > max_document_bytes) {
        return Result<BlueprintDocument>::Error(document_error(
            ErrorCode::kResourceExhausted, "Blueprint document exceeds the byte budget", "document",
            "Keep control payloads small and move bulk data into artifacts."));
    }
    auto parsed = io::parse_json(json_text, io::JsonParseOptions{.max_bytes = max_document_bytes});
    if (!parsed.ok()) return Result<BlueprintDocument>::Error(parsed.status());
    return from_json_value(parsed.value(), max_document_bytes);
}
Result<BlueprintDocument> BlueprintDocument::from_json_value(const nlohmann::json& parsed,
                                                             std::size_t max_document_bytes) try {
    if (!parsed.is_object()) {
        return Result<BlueprintDocument>::Error(document_error(
            ErrorCode::kJsonSyntax, "Blueprint document must be a JSON object", "document",
            "Send a BlueprintDocument v1/v2 or a legacy Blueprint Graph object."));
    }

    if (!parsed.contains("format")) {
        auto graph = Graph::from_json_value(parsed);
        if (!graph.ok()) return Result<BlueprintDocument>::Error(graph.status());
        return from_graph(std::move(graph).value());
    }

    BlueprintDocument document;
    document.format = parsed.value("format", std::string{});
    if (!parsed.contains("format_version") || !parsed["format_version"].is_number_unsigned()) {
        return Result<BlueprintDocument>::Error(
            document_error(ErrorCode::kTypeMismatch,
                           "Blueprint document format_version must be an unsigned integer",
                           "format_version", "Use format_version 1 or 2."));
    }
    const auto version = parsed["format_version"].get<std::uint64_t>();
    if (version > std::numeric_limits<std::uint32_t>::max()) {
        return Result<BlueprintDocument>::Error(document_error(
            ErrorCode::kInvalidArgument, "Blueprint document format_version is out of range",
            "format_version", "Use format_version 1 or 2."));
    }
    document.format_version = static_cast<std::uint32_t>(version);
    if (document.format_version != 1U &&
        document.format_version != kBlueprintDocumentFormatVersion) {
        return Result<BlueprintDocument>::Error(document_error(
            ErrorCode::kSchemaViolation, "unsupported Blueprint document format version",
            "format_version", "Use format_version 1 or 2."));
    }
    if (!parsed.contains("revision") || !parsed["revision"].is_number_unsigned()) {
        return Result<BlueprintDocument>::Error(document_error(
            ErrorCode::kTypeMismatch, "Blueprint document revision must be an unsigned integer",
            "revision", "Use a monotonic unsigned revision."));
    }
    document.revision = parsed["revision"].get<std::uint64_t>();
    if (!parsed.contains("content_digest") || !parsed["content_digest"].is_string()) {
        return Result<BlueprintDocument>::Error(document_error(
            ErrorCode::kFieldMissing, "Blueprint document content_digest is required",
            "content_digest", "Export the document through OpenOcean to calculate its digest."));
    }
    document.content_digest = parsed["content_digest"].get<std::string>();
    if (!parsed.contains("graph") || !parsed["graph"].is_object()) {
        return Result<BlueprintDocument>::Error(
            document_error(ErrorCode::kFieldMissing, "Blueprint document graph is required",
                           "graph", "Embed one valid Blueprint Graph object."));
    }
    auto graph = Graph::from_json_value(parsed["graph"]);
    if (!graph.ok()) return Result<BlueprintDocument>::Error(graph.status());
    document.graph = std::move(graph).value();
    if (document.format_version == kBlueprintDocumentFormatVersion) {
        if (!parsed.contains("simulation") || !parsed["simulation"].is_object()) {
            return Result<BlueprintDocument>::Error(document_error(
                ErrorCode::kFieldMissing, "Blueprint document v2 simulation object is required",
                "simulation", "Export the document through OpenOcean v2."));
        }
        try {
            document.simulation = parsed["simulation"].get<simulation::SimulationSpec>();
        } catch (const Json::exception&) {
            return Result<BlueprintDocument>::Error(
                document_error(ErrorCode::kTypeMismatch, "Blueprint simulation field type mismatch",
                               "simulation", "Use the PBE-04 simulation contract."));
        }
    }

    for (const auto* field : {"node_payloads", "parameters"}) {
        if (!parsed.contains(field) || !parsed[field].is_object()) {
            return Result<BlueprintDocument>::Error(
                document_error(ErrorCode::kTypeMismatch,
                               std::string("Blueprint document ") + field + " must be an object",
                               field, "Use an object keyed by stable ids."));
        }
    }
    for (auto it = parsed["node_payloads"].begin(); it != parsed["node_payloads"].end(); ++it) {
        document.node_payloads.emplace(it.key(), it.value());
    }
    for (auto it = parsed["parameters"].begin(); it != parsed["parameters"].end(); ++it) {
        document.parameters.emplace(it.key(), it.value());
    }

    if (document.format_version == 1U) {
        cache::FingerprintBuilder legacy_builder;
        auto legacy_status =
            legacy_builder.feed_json("blueprint_document", legacy_v1_semantic_json(document));
        if (!legacy_status.ok()) return Result<BlueprintDocument>::Error(std::move(legacy_status));
        auto legacy_fingerprint = legacy_builder.finalize_checked();
        if (legacy_fingerprint.is_error()) {
            return Result<BlueprintDocument>::Error(legacy_fingerprint.status());
        }
        const auto legacy_digest = "xxh256:" + legacy_fingerprint.value().to_hex();
        if (legacy_digest != document.content_digest) {
            return Result<BlueprintDocument>::Error(document_error(
                ErrorCode::kCacheCorrupt, "Blueprint document v1 content digest mismatch",
                "content_digest", "Reject the modified legacy document."));
        }
        document.format_version = kBlueprintDocumentFormatVersion;
        document.simulation = simulation::SimulationSpec{};
        auto migrated_status = document.refresh_content_digest();
        if (!migrated_status.ok())
            return Result<BlueprintDocument>::Error(std::move(migrated_status));
    }

    auto status = document.validate(max_document_bytes);
    if (!status.ok()) return Result<BlueprintDocument>::Error(std::move(status));
    auto actual = document.compute_content_digest();
    if (actual.is_error()) return Result<BlueprintDocument>::Error(actual.status());
    if (actual.value() != document.content_digest) {
        return Result<BlueprintDocument>::Error(document_error(
            ErrorCode::kCacheCorrupt, "Blueprint document content digest mismatch",
            "content_digest", "Re-export the document or reject the modified file."));
    }
    return Result<BlueprintDocument>::Ok(std::move(document));
} catch (const std::exception& error) {
    return Result<BlueprintDocument>::Error(document_error(
        ErrorCode::kParseError, error.what(), "document", "Correct the invalid document member."));
}

}  // namespace openocean::blueprint
