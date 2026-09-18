#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <new>
#include <string>

#include "openocean/artifact/shared_artifact_store.hpp"
#include "openocean/resource/resource_manager.hpp"

// This executable owns its allocation replacements. Only the explicitly guarded
// cleanup call rejects allocation; Catch assertions and setup run normally.
namespace {
thread_local bool deny_cleanup_allocations = false;
struct DenyCleanupAllocations {
    DenyCleanupAllocations() { deny_cleanup_allocations = true; }
    ~DenyCleanupAllocations() { deny_cleanup_allocations = false; }
};
}  // namespace

void* operator new(std::size_t size) {
    if (deny_cleanup_allocations) throw std::bad_alloc();
    if (void* pointer = std::malloc(size == 0 ? 1 : size)) return pointer;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete[](void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }

TEST_CASE("Shared Artifact shutdown drains without allocating and retains mapped budget",
          "[artifact][shared][shutdown][allocation-failure]") {
    using namespace openocean::artifact;
    auto ledger = std::make_shared<SharedArtifactBudgetLedger>(1024U * 1024U);
    SharedArtifactStore store({}, 42, ledger);
    SharedArtifactAllocationRequest request;
    request.run_id = "shutdown-test";
    request.node_id = "producer";
    request.artifact_id = "value";
    request.schema_id = "test.bytes";
    request.schema_version = "1";
    request.media_type = "application/octet-stream";
    request.producer_plugin_id = "test.plugin";
    request.producer_plugin_version = "1.0.0";
    request.bytes = 8;
    auto allocation = store.allocate(request);
    REQUIRE(allocation.ok());
    auto live_mapping = store.map_for_write(allocation.value().lease_id);
    REQUIRE(live_mapping.ok());
    live_mapping.value().data()[0] = 0x7f;
    const auto retained_bytes = ledger->bytes();
    REQUIRE(retained_bytes > 0);
    for (int index = 0; index < 16; ++index) REQUIRE(store.allocate(request).ok());
    bool threw = false;
    {
        DenyCleanupAllocations guard;
        try {
            store.shutdown();
            store.shutdown();
        } catch (...) {
            threw = true;
        }
    }
    REQUIRE_FALSE(threw);
    REQUIRE(store.stats().active_allocations == 0);
    REQUIRE(store.stats().total_bytes == 0);
    REQUIRE(store.stats().reserved_bytes == 0);
    REQUIRE(ledger->bytes() == retained_bytes);
    REQUIRE(live_mapping.value().data()[0] == 0);
    REQUIRE_FALSE(store.allocate(request).ok());
    live_mapping.value() = SharedArtifactMapping{};
    REQUIRE(ledger->bytes() == 0);
}

TEST_CASE("Resource Manager contains filesystem allocation failure and retries retained paths",
          "[resource][shutdown][allocation-failure]") {
    openocean::resource::ResourceManager manager;
    const auto directory = manager.create_temp_dir("openocean-cleanup-pressure-");
    REQUIRE_FALSE(directory.empty());
    const auto child = std::filesystem::path(directory) / "nested";
    std::filesystem::create_directory(child);
    {
        std::ofstream output(child / "data");
        output << "owned temporary data";
    }
    const auto failures = openocean::resource::ResourceManager::cleanup_failure_count();
    bool threw = false;
    {
        DenyCleanupAllocations guard;
        try {
            manager.force_release_all();
        } catch (...) {
            threw = true;
        }
    }
    REQUIRE_FALSE(threw);
    if (std::filesystem::exists(directory)) {
        REQUIRE(manager.active_resource_count() == 1);
        REQUIRE(manager.failed_cleanup_count() > 0);
        REQUIRE(manager.cleanup_status().code() == openocean::ErrorCode::kIoError);
        REQUIRE(openocean::resource::ResourceManager::cleanup_failure_count() > failures);
    } else {
        // A platform filesystem implementation may complete without allocating.
        REQUIRE(manager.active_resource_count() == 0);
    }
    manager.force_release_all();
    REQUIRE(manager.active_resource_count() == 0);
    REQUIRE(manager.cleanup_status().ok());
    REQUIRE_FALSE(std::filesystem::exists(directory));
}
