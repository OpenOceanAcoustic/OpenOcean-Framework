#include "openocean/artifact/shared_artifact_store.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <string>

using namespace openocean;
using namespace openocean::artifact;

namespace {

SharedArtifactAllocationRequest request(std::size_t bytes = 16U) {
    SharedArtifactAllocationRequest req;
    req.run_id = "run.shared.1";
    req.node_id = "node.bellhop";
    req.artifact_id = "pressure";
    req.schema_id = "openocean.tensor.complex64.v1";
    req.schema_version = "1";
    req.role = contracts::SonarRole::kPropagation;
    req.media_type = "application/vnd.openocean.tensor+binary";
    req.producer_plugin_id = "openocean.acoustic.bellhop2d";
    req.producer_plugin_version = "0.1.0";
    req.bytes = bytes;
    req.dtype = "complex64";
    req.shape = {2, 2};
    req.layout = "row_major";
    return req;
}

}  // namespace

TEST_CASE("SharedArtifactStore allocates commits and reads shared artifacts",
          "[unit][artifact][shared]") {
    SharedArtifactBudget budget;
    budget.max_total_bytes = 1024;
    budget.max_run_bytes = 1024;
    budget.max_node_bytes = 1024;
    SharedArtifactStore store(budget, 42);

    auto allocated = store.allocate(request());
    if (allocated.is_error() && allocated.status().code() == ErrorCode::kNotImplemented) {
        SUCCEED("shared memory is not implemented on this platform");
        return;
    }
    REQUIRE(allocated.ok());
    REQUIRE(allocated.value().bytes == 16U);
    REQUIRE(is_shared_memory_descriptor(allocated.value().descriptor));
    REQUIRE(allocated.value().descriptor.transport.attributes.at("generation") == "42");

    auto mapping = store.map_for_write(allocated.value().lease_id);
    REQUIRE(mapping.ok());
    REQUIRE(mapping.value().valid());
    REQUIRE(mapping.value().size() == 16U);
    const std::string text = "openocean-shared";
    std::memcpy(mapping.value().data(), text.data(), 16U);

    REQUIRE(store.commit(SharedArtifactCommitRequest{
        allocated.value().lease_id, "sha256:test-digest", 16U}).ok());

    auto descriptor = store.descriptor_for_lease(allocated.value().lease_id);
    REQUIRE(descriptor.ok());
    REQUIRE(descriptor.value().artifact.digest == "sha256:test-digest");
    REQUIRE(descriptor.value().attributes.at("dtype") == "complex64");
    REQUIRE(descriptor.value().attributes.at("shape") == "[2,2]");

    const auto json = artifact_descriptor_to_json(descriptor.value());
    auto reparsed = artifact_descriptor_from_json(json);
    REQUIRE(reparsed.ok());
    REQUIRE(reparsed.value().transport.kind == ArtifactTransportKind::kSharedMemory);
    REQUIRE(reparsed.value().transport.attributes.at("name") ==
            descriptor.value().transport.attributes.at("name"));

    auto read_mapping = store.map_for_read(descriptor.value());
    REQUIRE(read_mapping.ok());
    REQUIRE(std::string(reinterpret_cast<const char*>(read_mapping.value().data()), 16U) ==
            text);

    auto attrs = shared_artifact_snapshot_attributes(descriptor.value(), "artifact.0");
    REQUIRE(attrs.at("artifact.0.transport.kind") == "shared_memory");
    REQUIRE(attrs.at("artifact.0.transport.ephemeral") == "true");

    REQUIRE(store.release(allocated.value().lease_id).ok());
    REQUIRE_FALSE(store.map_for_read(descriptor.value()).ok());
}

TEST_CASE("SharedArtifactStore enforces budgets and defensive request validation",
          "[unit][artifact][shared][defensive]") {
    SharedArtifactBudget budget;
    budget.max_total_bytes = 8;
    SharedArtifactStore store(budget, 7);

    auto too_large = store.allocate(request(16));
    if (too_large.is_error() && too_large.status().code() == ErrorCode::kNotImplemented) {
        SUCCEED("shared memory is not implemented on this platform");
        return;
    }
    REQUIRE_FALSE(too_large.ok());
    REQUIRE(too_large.status().code() == ErrorCode::kResourceExhausted);

    auto invalid = request(4);
    invalid.node_id = "../bad";
    auto validation = validate_shared_artifact_allocation_request(
        invalid, budget, SharedArtifactStats{});
    REQUIRE_FALSE(validation.ok());
    REQUIRE(validation.field_path() == "node_id");
}
