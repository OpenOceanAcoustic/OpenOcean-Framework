#include "openocean/artifact/shared_artifact_store.hpp"

#include "openocean/hashing/hash_builder.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <limits>
#include <memory>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif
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
    REQUIRE(descriptor.value().transport.attributes.at("producer_digest_verified") == "false");
    REQUIRE(descriptor.value().transport.attributes.at("verified_content_digest").starts_with(
        "openocean-hash256:"));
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
    invalid.lease_ttl = std::chrono::milliseconds::max();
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

TEST_CASE("SharedArtifactStore rejects stale or forged committed descriptors",
          "[unit][artifact][shared][defensive]") {
    SharedArtifactStore store({}, 23);
    auto allocation = store.allocate(request(8));
    REQUIRE(allocation.ok());
    REQUIRE(store.commit({allocation.value().lease_id, "legacy:label", 8}).ok());
    const auto committed = store.descriptor_for_lease(allocation.value().lease_id);
    REQUIRE(committed.ok());
    auto descriptor = committed.value();
    SECTION("generation") { descriptor.transport.attributes["generation"] = "24"; }
    SECTION("size") { descriptor.artifact.size_bytes = 7; }
    SECTION("transport size") { descriptor.transport.attributes["bytes"] = "7"; }
    SECTION("offset") { descriptor.transport.attributes["offset"] = "1"; }
    SECTION("digest") { descriptor.artifact.digest = "legacy:other"; }
    SECTION("schema") { descriptor.artifact.schema_version = "2"; }
    SECTION("producer") { descriptor.artifact.producer_node_id = "other"; }
    SECTION("run") { descriptor.attributes["run_id"] = "other"; }
    SECTION("artifact URI") { descriptor.artifact.artifact_uri = "shm://other"; }
    const auto rejected = store.map_for_read(descriptor);
    REQUIRE_FALSE(rejected.ok());
    REQUIRE(rejected.status().field_path() == "descriptor");
    REQUIRE(store.map_for_read(committed.value()).ok());
}

TEST_CASE("SharedArtifactStore verifies bytes at commit and detects subsequent corruption",
          "[unit][artifact][shared][defensive]") {
    SharedArtifactStore store;
    auto allocation = store.allocate(request(8));
    REQUIRE(allocation.ok());
    auto writer = store.map_for_write(allocation.value().lease_id);
    REQUIRE(writer.ok());
    std::memcpy(writer.value().data(), "12345678", 8);
    hashing::HashBuilder hash;
    hash.update(writer.value().data(), writer.value().size());
    const auto digest = "openocean-hash256:" + hash.finalize().to_hex();
    REQUIRE_FALSE(store.commit({allocation.value().lease_id, "openocean-hash256:bad", 8}).ok());
    REQUIRE_FALSE(store.commit({allocation.value().lease_id,
                               "openocean-hash256:" + std::string(64, '0'), 8}).ok());
    REQUIRE_FALSE(store.descriptor_for_lease(allocation.value().lease_id).ok());
    REQUIRE(store.commit({allocation.value().lease_id, digest, 8}).ok());
    REQUIRE(store.descriptor_for_lease(allocation.value().lease_id).value().transport.attributes.at(
                "producer_digest_verified") == "true");
    REQUIRE_FALSE(store.commit({allocation.value().lease_id, "legacy:new", 8}).ok());
    auto descriptor = store.descriptor_for_lease(allocation.value().lease_id);
    REQUIRE(descriptor.ok());
    REQUIRE(store.map_for_read(descriptor.value()).ok());
    writer.value().data()[0] = 'x';
    auto corrupted = store.map_for_read(descriptor.value());
    REQUIRE_FALSE(corrupted.ok());
    REQUIRE(corrupted.status().field_path() == "digest");
}

TEST_CASE("SharedArtifactStore identity and budgets isolate simultaneous stores",
          "[unit][artifact][shared][budget]") {
    auto ledger = std::make_shared<SharedArtifactBudgetLedger>(16);
    SharedArtifactStore first({}, 1, ledger);
    SharedArtifactStore second({}, 1, ledger);
    auto a = first.allocate(request(8));
    auto b = second.allocate(request(8));
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    REQUIRE(a.value().shared_name != b.value().shared_name);
    REQUIRE(a.value().lease_id != b.value().lease_id);
    REQUIRE(ledger->bytes() == 16);
    REQUIRE_FALSE(first.allocate(request(1)).ok());
    REQUIRE_FALSE(second.allocate(request(1)).ok());
    REQUIRE(first.release(b.value().lease_id).ok());
    REQUIRE(ledger->bytes() == 16);
    first.shutdown();
    REQUIRE(ledger->bytes() == 8);
    REQUIRE(second.map_for_write(b.value().lease_id).ok());
    REQUIRE_FALSE(first.allocate(request(1)).ok());
    second.shutdown();
    REQUIRE(ledger->bytes() == 0);
}

TEST_CASE("SharedArtifactStore mappings retain physical budget until unmapped",
          "[unit][artifact][shared][budget]") {
    auto ledger = std::make_shared<SharedArtifactBudgetLedger>(8);
    SharedArtifactMapping kept;
    std::string name;
    {
        SharedArtifactStore store({}, 1, ledger);
        auto allocation = store.allocate(request(8));
        REQUIRE(allocation.ok());
        name = allocation.value().shared_name;
        auto mapping = store.map_for_write(allocation.value().lease_id);
        REQUIRE(mapping.ok());
        kept = std::move(mapping.value());
        REQUIRE_FALSE(mapping.value().valid());
        REQUIRE(kept.valid());
        REQUIRE(store.release(allocation.value().lease_id).ok());
        REQUIRE(store.stats().total_bytes == 0);
        REQUIRE(ledger->bytes() == 8);
#ifndef _WIN32
        REQUIRE_FALSE(map_named_shared_artifact_for_read(name, 8).ok());
#endif
    }
    REQUIRE(ledger->bytes() == 8);
    REQUIRE(kept.data()[0] == 0);
    kept = SharedArtifactMapping{};
    REQUIRE(ledger->bytes() == 0);
    REQUIRE_FALSE(map_named_shared_artifact_for_read(name, 8).ok());
}

TEST_CASE("SharedArtifactStore expiry prevents late commit and descriptor publication",
          "[unit][artifact][shared][defensive]") {
    SharedArtifactStore store;
    auto req = request(8);
    req.lease_ttl = std::chrono::milliseconds{10};
    auto pending = store.allocate(req);
    auto committed = store.allocate(req);
    REQUIRE(pending.ok());
    REQUIRE(committed.ok());
    REQUIRE(store.commit({committed.value().lease_id, "legacy:digest", 8}).ok());
    std::this_thread::sleep_for(std::chrono::milliseconds{20});
    REQUIRE_FALSE(store.commit({pending.value().lease_id, "legacy:digest", 8}).ok());
    REQUIRE_FALSE(store.descriptor_for_lease(committed.value().lease_id).ok());
    store.cleanup_expired();
    REQUIRE(store.stats().total_bytes == 0);
    REQUIRE_FALSE(map_named_shared_artifact_for_read(pending.value().shared_name, 8).ok());
    REQUIRE_FALSE(map_named_shared_artifact_for_read(committed.value().shared_name, 8).ok());
}

TEST_CASE("SharedArtifactBudgetLedger atomically bounds parallel allocation",
          "[unit][artifact][shared][budget]") {
    auto ledger = std::make_shared<SharedArtifactBudgetLedger>(32);
    std::atomic<int> allocated{0};
    std::atomic<int> ready{0};
    std::atomic<bool> release{false};
    std::vector<std::thread> threads;
    for (int i = 0; i < 12; ++i) {
        threads.emplace_back([&] {
            SharedArtifactStore store({}, 1, ledger);
            auto allocation = store.allocate(request(8));
            if (allocation.ok()) ++allocated;
            ++ready;
            while (!release.load()) std::this_thread::yield();
        });
    }
    while (ready.load() != 12) std::this_thread::yield();
    const auto accepted = allocated.load();
    const auto used = ledger->bytes();
    release = true;
    for (auto& thread : threads) thread.join();
    REQUIRE(accepted == 4);
    REQUIRE(used == 32);
    REQUIRE(ledger->bytes() == 0);
    REQUIRE_FALSE(ledger->try_reserve(std::numeric_limits<std::size_t>::max()));
}

#ifndef _WIN32
TEST_CASE("SharedArtifactStore POSIX mappings enforce size and namespace",
          "[unit][artifact][shared][defensive]") {
    SharedArtifactStore store;
    auto allocation = store.allocate(request(8));
    REQUIRE(allocation.ok());
    REQUIRE_FALSE(map_named_shared_artifact_for_read(allocation.value().shared_name, 7).ok());
    REQUIRE_FALSE(map_named_shared_artifact_for_write(allocation.value().shared_name, 9).ok());
    REQUIRE_FALSE(map_named_shared_artifact_for_read("Local\\OpenOcean_/other", 8).ok());
    REQUIRE_FALSE(map_named_shared_artifact_for_write("Local\\OpenOcean_../other", 8).ok());
    REQUIRE_FALSE(map_named_shared_artifact_for_read("Local\\OpenOcean_", 8).ok());
}

TEST_CASE("SharedArtifactStore exchanges bytes with an external POSIX process",
          "[unit][artifact][shared][worker]") {
    SharedArtifactStore store;
    auto allocation = store.allocate(request(8));
    REQUIRE(allocation.ok());
    const auto child = ::fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        auto external = map_named_shared_artifact_for_write(allocation.value().shared_name, 8);
        if (external.is_error()) ::_exit(1);
        std::memcpy(external.value().data(), "child-ok", 8);
        ::_exit(0);
    }
    int status = 0;
    REQUIRE(::waitpid(child, &status, 0) == child);
    REQUIRE(WIFEXITED(status));
    REQUIRE(WEXITSTATUS(status) == 0);
    REQUIRE(store.commit({allocation.value().lease_id, "legacy:child", 8}).ok());
    auto descriptor = store.descriptor_for_lease(allocation.value().lease_id);
    REQUIRE(descriptor.ok());
    auto reader = store.map_for_read(descriptor.value());
    REQUIRE(reader.ok());
    REQUIRE(std::string(reinterpret_cast<const char*>(reader.value().data()), 8) == "child-ok");
}
#endif

TEST_CASE("SharedArtifactStore transfers multi-page payloads and external views never own the name",
          "[unit][artifact][shared][worker]") {
    constexpr std::size_t bytes = 2U * 1024U * 1024U;
    SharedArtifactStore store(SharedArtifactBudget{bytes, bytes, bytes});
    auto allocation = store.allocate(request(bytes));
    REQUIRE(allocation.ok());
    std::string digest;
    {
        auto writer = map_named_shared_artifact_for_write(allocation.value().shared_name, bytes);
        REQUIRE(writer.ok());
        std::memset(writer.value().data(), 0x5a, bytes);
        hashing::HashBuilder hash;
        hash.update(writer.value().data(), bytes);
        digest = "openocean-hash256:" + hash.finalize().to_hex();
    }
    // Closing an external handle must never unlink the owner's still-live name.
    REQUIRE(map_named_shared_artifact_for_write(allocation.value().shared_name, bytes).ok());
    REQUIRE(store.commit({allocation.value().lease_id, digest, bytes}).ok());
    auto descriptor = store.descriptor_for_lease(allocation.value().lease_id);
    REQUIRE(descriptor.ok());
    auto reader = store.map_for_read(descriptor.value());
    REQUIRE(reader.ok());
    REQUIRE(reader.value().data()[0] == 0x5a);
    REQUIRE(reader.value().data()[bytes - 1] == 0x5a);
}

TEST_CASE("SharedArtifactStore returns engine budget after platform allocation failure",
          "[unit][artifact][shared][budget]") {
    auto ledger = std::make_shared<SharedArtifactBudgetLedger>(std::numeric_limits<std::size_t>::max());
    SharedArtifactStore store({}, 1, ledger);
    auto oversized = store.allocate(request(std::numeric_limits<std::size_t>::max()));
    REQUIRE_FALSE(oversized.ok());
    REQUIRE(oversized.status().code() == ErrorCode::kResourceExhausted);
    REQUIRE(ledger->bytes() == 0);
    REQUIRE(store.stats().active_allocations == 0);
}
