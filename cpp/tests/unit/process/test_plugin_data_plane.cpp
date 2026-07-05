#include "openocean/process/plugin_data_plane.hpp"

#include "openocean/wire/stable_abi.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace openocean;
using namespace openocean::process;

namespace {

contracts::PayloadSchema sum_schema() {
    contracts::PayloadSchema schema;
    schema.schema_id = "example.data_plane.sum_request.v1";
    schema.schema_version = "1";
    contracts::FieldSchema lhs;
    lhs.id = "lhs";
    lhs.type = contracts::PayloadValueType::kFloat64;
    lhs.required = true;
    contracts::FieldSchema rhs;
    rhs.id = "rhs";
    rhs.type = contracts::PayloadValueType::kFloat64;
    rhs.required = true;
    schema.fields = {lhs, rhs};
    return schema;
}

ProcessPoolKey key() {
    ProcessPoolKey out;
    out.plugin_id = "openocean.example.data_plane";
    out.plugin_version = "1.2.3";
    out.abi_version = "openocean.process.abi.v1";
    out.manifest_node_id = "Example.DataPlane.Worker";
    out.cache_identity = "worker.contract.v1";
    out.executable_digest = "xxh256:worker";
    out.protocol_version = kProcessWorkerProtocolV3;
    out.environment_fingerprint = "env:unit";
    out.generation = 42;
    return out;
}

artifact::ArtifactDescriptor shared_descriptor() {
    artifact::ArtifactDescriptor descriptor;
    descriptor.artifact.artifact_id = "artifact-1";
    descriptor.artifact.schema_id = "example.artifact.v1";
    descriptor.artifact.schema_version = "1";
    descriptor.artifact.role = contracts::SonarRole::kPropagation;
    descriptor.artifact.media_type = "application/octet-stream";
    descriptor.artifact.artifact_uri = "shm://oo.shared.1";
    descriptor.artifact.digest = "xxh256:artifact";
    descriptor.artifact.size_bytes = 16;
    descriptor.artifact.producer_node_id = "worker";
    descriptor.artifact.producer_plugin_id = "openocean.example.data_plane";
    descriptor.artifact.producer_plugin_version = "1.2.3";
    descriptor.transport.kind = artifact::ArtifactTransportKind::kSharedMemory;
    descriptor.transport.root_id = artifact::kSharedArtifactRootId;
    descriptor.transport.attributes["shared_name"] = "oo.shared.1";
    descriptor.attributes["dtype"] = "float64";
    return descriptor;
}

}  // namespace

TEST_CASE("PluginDataPlane: materializes worker, envelope, and artifact facts",
          "[unit][process][data_plane][cache][snapshot]") {
    const auto schema = sum_schema();
    auto envelope = wire::make_inline_payload_envelope(schema,
                                                       "SumRequest",
                                                       R"json({"lhs":1.0,"rhs":2.0})json");
    REQUIRE(envelope.ok());

    PluginDataPlaneFacts facts;
    facts.worker = key();
    facts.input_envelope = envelope.value();
    facts.output_artifacts.push_back(shared_descriptor());

    auto materialized = materialize_plugin_data_plane(facts);
    REQUIRE(materialized.ok());

    const auto attrs = materialized.snapshot_attributes;
    REQUIRE(attrs.at("data_plane.worker.plugin_id") == facts.worker.plugin_id);
    REQUIRE(attrs.at("data_plane.worker.protocol") == kProcessWorkerProtocolV3);
    REQUIRE(attrs.at("data_plane.worker.executable_digest") == "xxh256:worker");
    REQUIRE(attrs.at("data_plane.input.stable_abi_version") == wire::kStableAbiVersion);
    REQUIRE(attrs.at("data_plane.input.encoding") == wire::kStablePayloadEncoding);
    REQUIRE(attrs.at("data_plane.input.schema_id") == schema.schema_id);
    REQUIRE(attrs.at("data_plane.input.interface_hash") ==
            wire::interface_hash_for_schema(schema));
    REQUIRE(attrs.at("data_plane.output.artifact.0.artifact_id") == "artifact-1");
    REQUIRE(attrs.at("data_plane.output.artifact.0.transport.kind") == "shared_memory");

    REQUIRE(materialized.cache_identity_fragment.find("xxh256:") == 0);

    auto changed = facts;
    changed.output_artifacts.front().artifact.digest = "xxh256:changed-artifact";
    auto changed_materialized = materialize_plugin_data_plane(changed);
    REQUIRE(changed_materialized.ok());
    REQUIRE(changed_materialized.cache_identity_fragment !=
            materialized.cache_identity_fragment);
}

TEST_CASE("PluginDataPlane: rejects invalid envelope facts defensively",
          "[unit][process][data_plane][defensive]") {
    PluginDataPlaneFacts facts;
    facts.worker = key();
    wire::PayloadEnvelope broken;
    broken.schema_id = "missing.hash";
    facts.input_envelope = broken;

    auto materialized = materialize_plugin_data_plane(facts);
    REQUIRE_FALSE(materialized.ok());
    REQUIRE_FALSE(materialized.validation.diagnostics.empty());
    REQUIRE(materialized.validation.diagnostics.front().field_path == "input_envelope");
}
