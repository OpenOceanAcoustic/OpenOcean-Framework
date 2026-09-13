#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/resource/scoped_temp_dir.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace openocean;
using namespace openocean::artifact;

namespace {

ArtifactDescriptor descriptor(ArtifactTransportKind kind = ArtifactTransportKind::kFile) {
    ArtifactDescriptor out;
    out.artifact.artifact_id = "artifact-1";
    out.artifact.schema_id = "openocean.test.artifact.v1";
    out.artifact.schema_version = "1";
    out.artifact.media_type = "application/octet-stream";
    out.artifact.artifact_uri = "file://artifact.bin";
    out.artifact.digest = "sha256:abc";
    out.artifact.size_bytes = 4;
    out.artifact.producer_node_id = "node";
    out.artifact.producer_plugin_id = "plugin";
    out.artifact.producer_plugin_version = "1.0.0";
    out.transport.kind = kind;
    out.transport.root_id = "root";
    out.transport.path = "artifact.bin";
    out.transport.content_encoding = "binary";
    out.transport.attributes["layout"] = "flat";
    out.attributes["purpose"] = "test";
    return out;
}

}  // namespace

TEST_CASE("ArtifactTransport: kind conversion covers all public transport names",
          "[unit][artifact]") {
    REQUIRE(to_string(ArtifactTransportKind::kFile) == "file");
    REQUIRE(to_string(ArtifactTransportKind::kMemoryMap) == "memory_map");
    REQUIRE(to_string(ArtifactTransportKind::kSharedMemory) == "shared_memory");
    REQUIRE(to_string(ArtifactTransportKind::kExternalUri) == "external_uri");
    REQUIRE(to_string(ArtifactTransportKind::kUnknown) == "unknown");

    REQUIRE(artifact_transport_kind_from_string("file") == ArtifactTransportKind::kFile);
    REQUIRE(artifact_transport_kind_from_string("memory_map") == ArtifactTransportKind::kMemoryMap);
    REQUIRE(artifact_transport_kind_from_string("shared_memory") == ArtifactTransportKind::kSharedMemory);
    REQUIRE(artifact_transport_kind_from_string("external_uri") == ArtifactTransportKind::kExternalUri);
    REQUIRE(artifact_transport_kind_from_string("bad") == ArtifactTransportKind::kUnknown);
}

TEST_CASE("ArtifactDescriptor: JSON and payload round-trip preserve facts",
          "[unit][artifact]") {
    const auto original = descriptor();
    const auto text = artifact_descriptor_to_json(original);

    REQUIRE(is_artifact_descriptor_json(text));
    REQUIRE_FALSE(is_artifact_descriptor_json("[]"));
    REQUIRE_FALSE(is_artifact_descriptor_json(R"json({"kind":"wrong"})json"));

    auto parsed = artifact_descriptor_from_json(text);
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value() == original);

    std::vector<std::uint8_t> payload(text.begin(), text.end());
    REQUIRE(is_artifact_descriptor_payload(payload));
    auto from_payload = artifact_descriptor_from_payload(payload);
    REQUIRE(from_payload.ok());
    REQUIRE(from_payload.value() == original);
}

TEST_CASE("ArtifactDescriptor: malformed JSON is rejected structurally",
          "[unit][artifact][defensive]") {
    REQUIRE_FALSE(artifact_descriptor_from_json("not json").ok());
    REQUIRE_FALSE(artifact_descriptor_from_json(R"json({"kind":"wrong"})json").ok());
    REQUIRE_FALSE(artifact_descriptor_from_json(
                      R"json({"kind":"openocean.artifact_descriptor","descriptor_version":0})json")
                      .ok());
    REQUIRE_FALSE(artifact_descriptor_from_json(
                      R"json({"kind":"openocean.artifact_descriptor","descriptor_version":99})json")
                      .ok());
    REQUIRE_FALSE(artifact_descriptor_from_json(
                      R"json({"kind":"openocean.artifact_descriptor","descriptor_version":1})json")
                      .ok());
    REQUIRE_FALSE(artifact_descriptor_from_payload({}).ok());
}

TEST_CASE("ArtifactDescriptor: validation rejects unsafe paths and incomplete metadata",
          "[unit][artifact][defensive]") {
    auto missing = descriptor();
    missing.artifact.digest.clear();
    REQUIRE_FALSE(validate_artifact_descriptor(missing).ok());

    auto unknown = descriptor(ArtifactTransportKind::kUnknown);
    REQUIRE_FALSE(validate_artifact_descriptor(unknown).ok());

    auto empty_path = descriptor();
    empty_path.transport.path.clear();
    REQUIRE_FALSE(validate_artifact_descriptor(empty_path).ok());

    auto parent = descriptor();
    parent.transport.path = "../artifact.bin";
    REQUIRE_FALSE(validate_artifact_descriptor(parent).ok());

    auto absolute = descriptor();
    absolute.transport.path = std::filesystem::temp_directory_path() / "artifact.bin";
    REQUIRE_FALSE(validate_artifact_descriptor(absolute).ok());

    auto shared = descriptor(ArtifactTransportKind::kSharedMemory);
    shared.transport.path.clear();
    REQUIRE(validate_artifact_descriptor(shared).ok());

    auto external = descriptor(ArtifactTransportKind::kExternalUri);
    external.transport.path.clear();
    REQUIRE(validate_artifact_descriptor(external).ok());
}

TEST_CASE("ArtifactDescriptor: resolve enforces roots existence and size",
          "[unit][artifact]") {
    resource::ScopedTempDir temp("oo_artifact_");
    const auto root = std::filesystem::path(temp.path());
    const auto file = root / "artifact.bin";
    {
        std::ofstream out(file, std::ios::binary);
        out << "data";
    }

    ArtifactPathPolicy policy;
    policy.base_root = root;
    policy.require_existing_file = true;
    policy.require_size_match = true;

    auto valid = descriptor();
    auto resolved = resolve_artifact_descriptor(valid, policy);
    REQUIRE(resolved.ok());
    REQUIRE(resolved.value().local_path_checked);
    REQUIRE(resolved.value().resolved_path.filename() == "artifact.bin");

    auto wrong_size = valid;
    wrong_size.artifact.size_bytes = 9;
    REQUIRE_FALSE(resolve_artifact_descriptor(wrong_size, policy).ok());

    auto missing = valid;
    missing.transport.path = "missing.bin";
    REQUIRE_FALSE(resolve_artifact_descriptor(missing, policy).ok());

    ArtifactPathPolicy outside_policy;
    outside_policy.allowed_roots = {root / "allowed"};
    REQUIRE_FALSE(resolve_artifact_descriptor(valid, outside_policy).ok());
}

TEST_CASE("ArtifactDescriptor: snapshot attributes and fingerprints are stable",
          "[unit][artifact][cache]") {
    auto first = descriptor();
    auto attrs = artifact_snapshot_attributes(first, "artifact");

    REQUIRE(attrs.at("artifact.descriptor_version") == "1");
    REQUIRE(attrs.at("artifact.artifact_id") == "artifact-1");
    REQUIRE(attrs.at("artifact.transport.kind") == "file");
    REQUIRE(attrs.at("artifact.transport.mmap_hint") == "false");

    auto fp1 = artifact_semantic_fingerprint(first);
    REQUIRE(fp1.ok());

    auto second = first;
    second.artifact.digest = "sha256:different";
    auto fp2 = artifact_semantic_fingerprint(second);
    REQUIRE(fp2.ok());
    REQUIRE(fp1.value() != fp2.value());
}

TEST_CASE("ArtifactDescriptor rejects wrong JSON field types without terminating the host",
          "[unit][artifact][defensive][json]") {
    const auto valid = nlohmann::json::parse(artifact_descriptor_to_json(descriptor()));
    for (const auto* field : {"/kind", "/transport/kind", "/transport/path", "/transport/root_id",
                             "/transport/content_encoding", "/transport/mmap_hint",
                             "/artifact/schema_id", "/artifact/size_bytes",
                             "/attributes", "/transport/attributes",
                             "/attributes/purpose", "/transport/attributes/layout"}) {
        auto malformed = valid;
        malformed[nlohmann::json::json_pointer(field)] = nlohmann::json::array();
        CAPTURE(field);
        const auto text = malformed.dump();
        auto result = artifact_descriptor_from_json(text);
        REQUIRE(result.is_error());
        REQUIRE(result.status().code() == ErrorCode::kTypeMismatch);
        const std::vector<std::uint8_t> payload(text.begin(), text.end());
        REQUIRE(artifact_descriptor_from_payload(payload).is_error());
    }
    for (const auto& invalid_version : {nlohmann::json(1.5), nlohmann::json(-1), nlohmann::json(true),
                                        nlohmann::json(std::uint64_t{4294967297ULL})}) {
        auto malformed = valid;
        malformed["descriptor_version"] = invalid_version;
        REQUIRE(artifact_descriptor_from_json(malformed.dump()).is_error());
    }
    auto negative_size = valid;
    negative_size["artifact"]["size_bytes"] = -1;
    REQUIRE(artifact_descriptor_from_json(negative_size.dump()).is_error());
    REQUIRE_FALSE(is_artifact_descriptor_json(R"({"kind":[]})"));
    REQUIRE_FALSE(is_artifact_descriptor_json("{broken"));
}

TEST_CASE("ArtifactRef and AuditReport propagate malformed nested values as errors",
          "[unit][artifact][defensive][json]") {
    const auto valid = nlohmann::json::parse(descriptor().artifact.to_json());
    for (const auto* field : {"artifact_id", "schema_id", "schema_version", "media_type",
                             "artifact_uri", "digest", "producer_node_id",
                             "producer_plugin_id", "producer_plugin_version", "size_bytes"}) {
        auto malformed = valid;
        malformed[field] = nlohmann::json::array();
        CAPTURE(field);
        REQUIRE(contracts::ArtifactRef::from_json(malformed.dump()).is_error());
        nlohmann::json audit{{"artifact", malformed}};
        REQUIRE(contracts::AuditReport::from_json(audit.dump()).is_error());
    }
    for (const auto* text : {R"({"trace_status":false})", R"({"semantic_status":[]})",
                             R"({"diagnostics":{}})", R"({"diagnostics":[42]})",
                             R"({"diagnostics":[{"asset_id":false}]})"}) {
        REQUIRE(contracts::AuditReport::from_json(text).is_error());
    }
    const auto nested = R"({"diagnostics":[{"code":"nested","message":"failure", "asset_id":"asset-A","call_site_path":"a/b/c"}]})";
    auto audit = contracts::AuditReport::from_json(nested);
    REQUIRE(audit.ok());
    REQUIRE(audit.value().diagnostics.front().asset_id == "asset-A");
    REQUIRE(audit.value().diagnostics.front().call_site_path == "a/b/c");
}
