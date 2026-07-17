#include "openocean/artifact/shared_artifact_store.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstring>
#include <string>
#include <thread>

using namespace openocean;
using namespace openocean::artifact;

namespace {

SharedArtifactAllocationRequest request(std::size_t bytes = 16U) {
    SharedArtifactAllocationRequest req;
    req.run_id = "run.shared.1";
    req.node_id = "node.compute";
    req.artifact_id = "result";
    req.schema_id = "openocean.tensor.complex64.v1";
    req.schema_version = "1";
    req.media_type = "application/vnd.openocean.tensor+binary";
    req.producer_plugin_id = "openocean.example.compute";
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

TEST_CASE("SharedArtifactStore exposes only Framework-owned named mappings to workers",
          "[unit][artifact][shared][worker]") {
    SharedArtifactStore store(SharedArtifactBudget{64, 64, 64}, 17);
    auto allocated = store.allocate(request(8));
    if (allocated.is_error() && allocated.status().code() == ErrorCode::kNotImplemented) {
        SUCCEED("shared memory is not implemented on this platform");
        return;
    }
    REQUIRE(allocated.ok());

    auto external = map_named_shared_artifact_for_write(
        allocated.value().shared_name, allocated.value().bytes);
    REQUIRE(external.ok());
    const std::string value = "worker42";
    std::memcpy(external.value().data(), value.data(), value.size());
    REQUIRE(store.commit({allocated.value().lease_id, "sha256:worker", 8}).ok());

    auto mapped = store.map_for_read(
        store.descriptor_for_lease(allocated.value().lease_id).value());
    REQUIRE(mapped.ok());
    REQUIRE(std::string(reinterpret_cast<const char*>(mapped.value().data()), 8U) ==
            value);

    auto external_read = map_named_shared_artifact_for_read(
        allocated.value().shared_name, allocated.value().bytes);
    REQUIRE(external_read.ok());
    REQUIRE(std::string(
                reinterpret_cast<const char*>(external_read.value().data()), 8U) ==
            value);

    REQUIRE_FALSE(map_named_shared_artifact_for_write("Local\\OtherProduct", 8).ok());
    REQUIRE_FALSE(map_named_shared_artifact_for_write("Local\\OpenOcean_invalid", 0).ok());
    REQUIRE_FALSE(map_named_shared_artifact_for_read("Local\\OtherProduct", 8).ok());
    REQUIRE_FALSE(map_named_shared_artifact_for_read("Local\\OpenOcean_invalid", 0).ok());
}

TEST_CASE("SharedArtifactStore validates every allocation identity field",
          "[unit][artifact][shared][defensive]") {
    SharedArtifactBudget budget;
    SharedArtifactStats stats;
    auto base = request(4);

    auto invalid = base;
    invalid.run_id.clear();
    REQUIRE_FALSE(validate_shared_artifact_allocation_request(invalid, budget, stats).ok());

    invalid = base;
    invalid.node_id = "bad/node";
    REQUIRE_FALSE(validate_shared_artifact_allocation_request(invalid, budget, stats).ok());

    invalid = base;
    invalid.artifact_id = "bad artifact";
    REQUIRE_FALSE(validate_shared_artifact_allocation_request(invalid, budget, stats).ok());

    invalid = base;
    invalid.schema_id.clear();
    REQUIRE_FALSE(validate_shared_artifact_allocation_request(invalid, budget, stats).ok());

    invalid = base;
    invalid.schema_version.push_back('\0');
    REQUIRE_FALSE(validate_shared_artifact_allocation_request(invalid, budget, stats).ok());

    invalid = base;
    invalid.media_type.clear();
    REQUIRE_FALSE(validate_shared_artifact_allocation_request(invalid, budget, stats).ok());

    invalid = base;
    invalid.bytes = 0;
    REQUIRE_FALSE(validate_shared_artifact_allocation_request(invalid, budget, stats).ok());

    invalid = base;
    invalid.lease_ttl = std::chrono::milliseconds{0};
    REQUIRE_FALSE(validate_shared_artifact_allocation_request(invalid, budget, stats).ok());

    invalid = base;
    invalid.dtype.push_back('\0');
    REQUIRE_FALSE(validate_shared_artifact_allocation_request(invalid, budget, stats).ok());

    invalid = base;
    invalid.shape = {2, 0};
    REQUIRE_FALSE(validate_shared_artifact_allocation_request(invalid, budget, stats).ok());
}

TEST_CASE("SharedArtifactStore enforces run and node budgets independently",
          "[unit][artifact][shared][defensive]") {
    SharedArtifactBudget budget;
    budget.max_total_bytes = 64;
    budget.max_run_bytes = 12;
    budget.max_node_bytes = 8;
    SharedArtifactStore store(budget, 5);

    auto first = store.allocate(request(8));
    if (first.is_error() && first.status().code() == ErrorCode::kNotImplemented) {
        SUCCEED("shared memory is not implemented on this platform");
        return;
    }
    REQUIRE(first.ok());

    auto node_excess = store.allocate(request(1));
    REQUIRE_FALSE(node_excess.ok());
    REQUIRE(node_excess.status().field_path() == "node_id");

    auto other_node = request(4);
    other_node.node_id = "node.other";
    REQUIRE(store.allocate(other_node).ok());

    auto run_excess = request(1);
    run_excess.node_id = "node.third";
    auto rejected = store.allocate(run_excess);
    REQUIRE_FALSE(rejected.ok());
    REQUIRE(rejected.status().field_path() == "run_id");
}

TEST_CASE("SharedArtifactStore rejects premature and corrupt lease operations",
          "[unit][artifact][shared][defensive]") {
    SharedArtifactBudget budget;
    budget.max_total_bytes = 128;
    SharedArtifactStore store(budget, 6);

    auto allocated = store.allocate(request(8));
    if (allocated.is_error() && allocated.status().code() == ErrorCode::kNotImplemented) {
        SUCCEED("shared memory is not implemented on this platform");
        return;
    }
    REQUIRE(allocated.ok());

    REQUIRE_FALSE(store.descriptor_for_lease(allocated.value().lease_id).ok());
    REQUIRE_FALSE(store.map_for_read(allocated.value().descriptor).ok());
    REQUIRE_FALSE(store.map_for_write("missing").ok());
    REQUIRE_FALSE(store.commit({"", "sha256:test", 8}).ok());
    REQUIRE_FALSE(store.commit({allocated.value().lease_id, "", 8}).ok());
    REQUIRE_FALSE(store.commit({"missing", "sha256:test", 8}).ok());
    REQUIRE_FALSE(store.commit({allocated.value().lease_id, "sha256:test", 7}).ok());

    REQUIRE(store.commit({allocated.value().lease_id, "sha256:test", 8}).ok());
    REQUIRE_FALSE(store.map_for_write(allocated.value().lease_id).ok());

    ArtifactDescriptor file_descriptor;
    file_descriptor.transport.kind = ArtifactTransportKind::kFile;
    REQUIRE_FALSE(store.map_for_read(file_descriptor).ok());
}

TEST_CASE("SharedArtifactStore cleanup and shutdown are idempotent",
          "[unit][artifact][shared][defensive]") {
    SharedArtifactBudget budget;
    budget.max_total_bytes = 128;
    SharedArtifactStore store(budget, 9);

    auto expired_request = request(8);
    expired_request.lease_ttl = std::chrono::milliseconds{1};
    auto allocated = store.allocate(expired_request);
    if (allocated.is_error() && allocated.status().code() == ErrorCode::kNotImplemented) {
        SUCCEED("shared memory is not implemented on this platform");
        return;
    }
    REQUIRE(allocated.ok());
    REQUIRE(store.stats().active_allocations == 1);

    std::this_thread::sleep_for(std::chrono::milliseconds{5});
    store.cleanup_expired();
    REQUIRE(store.stats().active_allocations == 0);

    auto live = store.allocate(request(8));
    REQUIRE(live.ok());
    REQUIRE(store.commit({live.value().lease_id, "sha256:test", 8}).ok());
    REQUIRE(store.stats().committed_allocations == 1);
    store.shutdown();
    store.shutdown();
    REQUIRE(store.stats().active_allocations == 0);
    REQUIRE(store.release(live.value().lease_id).ok());
}
