#pragma once

#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
#include "openocean/contracts/artifact_ref.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace openocean::artifact {

inline constexpr std::string_view kSharedArtifactTransportKind = "shared_memory";
inline constexpr std::string_view kSharedArtifactRootId = "openocean.shared";
// Explicit alpha wire layout. V1 raw mappings are rejected, never guessed.
// 64-byte header: magic "OOSHM002" then seven little-endian uint64 words:
// version=2, header_bytes=64, payload_bytes, generation, ~payload_bytes,
// ~generation, FNV-1a-64 of the first 56 bytes. Payload starts at offset 64.
// This detects metadata corruption, not deliberate modification by hostile code.
// alloc_request/alloc_response negotiate shared_layout; descriptors carry
// layout_version, offset and mapping_bytes in transport.attributes.
inline constexpr std::string_view kSharedArtifactLayoutVersion = "openocean.shared.v2";
inline constexpr std::size_t kSharedArtifactHeaderBytes = 64;

// Per-store/run/node limits count logical payload bytes. The shared ledger below
// bounds OS backing pages, including the versioned header and page rounding.
struct SharedArtifactBudget {
    std::size_t max_total_bytes = 0;
    std::size_t max_run_bytes = 0;
    std::size_t max_node_bytes = 0;
};

// Share one ledger across per-run stores to enforce the engine-wide physical
// allocation budget. A live local mapping retains its reservation after release.
class SharedArtifactBudgetLedger {
public:
    explicit SharedArtifactBudgetLedger(std::size_t max_total_bytes) noexcept
        : limit_(max_total_bytes) {}
    [[nodiscard]] bool try_reserve(std::size_t bytes) noexcept;
    void release(std::size_t bytes) noexcept;
    [[nodiscard]] std::size_t bytes() const noexcept { return bytes_.load(); }
    [[nodiscard]] std::size_t limit() const noexcept { return limit_; }
private:
    const std::size_t limit_;
    std::atomic<std::size_t> bytes_{0};
};

struct SharedArtifactAllocationRequest {
    std::string run_id;
    std::string node_id;
    std::string artifact_id;
    std::string schema_id;
    std::string schema_version = "1";
    std::string media_type = "application/octet-stream";
    std::string producer_plugin_id;
    std::string producer_plugin_version;
    std::size_t bytes = 0;
    std::string dtype;
    std::vector<std::uint64_t> shape;
    std::string layout = "row_major";
    std::chrono::milliseconds lease_ttl{300000};
    bool ephemeral = true;
};

struct SharedArtifactCommitRequest {
    std::string lease_id;
    // openocean-hash256 is verified against bytes; other legacy labels remain
    // opaque producer metadata. All commits capture an independently computed
    // content digest exposed in transport.attributes["verified_content_digest"].
    std::string digest;
    std::size_t bytes_written = 0;
};

struct SharedArtifactAllocation {
    ArtifactDescriptor descriptor;
    std::string lease_id;
    std::string shared_name;
    std::size_t bytes = 0;
    std::chrono::steady_clock::time_point expires_at{};
};

// Required backing bytes for one mapping (header plus payload, rounded to OS pages).
[[nodiscard]] Result<std::size_t> shared_artifact_reserved_bytes(std::size_t payload_bytes);

struct SharedArtifactStats {
    std::size_t active_allocations = 0;
    std::size_t committed_allocations = 0;
    std::size_t total_bytes = 0;
    std::size_t peak_bytes = 0;
    // Backing pages for live store leases; the global ledger also retains pages
    // held by local views after a lease is released.
    std::size_t reserved_bytes = 0;
    std::size_t peak_reserved_bytes = 0;
    std::uint64_t generation = 0;
};

class SharedArtifactMapping {
public:
    SharedArtifactMapping() = default;
    ~SharedArtifactMapping();

    SharedArtifactMapping(const SharedArtifactMapping&) = delete;
    SharedArtifactMapping& operator=(const SharedArtifactMapping&) = delete;
    SharedArtifactMapping(SharedArtifactMapping&& other) noexcept;
    SharedArtifactMapping& operator=(SharedArtifactMapping&& other) noexcept;

    [[nodiscard]] bool valid() const noexcept { return data_ != nullptr; }
    [[nodiscard]] std::uint8_t* data() noexcept { return data_ ? data_ + offset_ : nullptr; }
    [[nodiscard]] const std::uint8_t* data() const noexcept { return data_ ? data_ + offset_ : nullptr; }
    [[nodiscard]] std::size_t size() const noexcept { return size_; }

private:
    friend class SharedArtifactStore;
    friend SharedArtifactMapping make_shared_artifact_mapping(
        std::uint8_t* data,
        std::size_t size,
        std::shared_ptr<void> handle,
        std::size_t offset) noexcept;

    SharedArtifactMapping(std::uint8_t* data,
                          std::size_t size,
                          std::shared_ptr<void> handle,
                          std::size_t offset) noexcept;

    void reset() noexcept;

    std::uint8_t* data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t offset_ = 0;
    std::shared_ptr<void> handle_;
};

class SharedArtifactStore {
public:
    explicit SharedArtifactStore(SharedArtifactBudget budget = {},
                                 std::uint64_t generation = 1,
                                 std::shared_ptr<SharedArtifactBudgetLedger> ledger = {});
    ~SharedArtifactStore();

    SharedArtifactStore(const SharedArtifactStore&) = delete;
    SharedArtifactStore& operator=(const SharedArtifactStore&) = delete;
    SharedArtifactStore(SharedArtifactStore&&) = delete;
    SharedArtifactStore& operator=(SharedArtifactStore&&) = delete;

    [[nodiscard]] Result<SharedArtifactAllocation> allocate(
        const SharedArtifactAllocationRequest& request);
    [[nodiscard]] Result<SharedArtifactMapping> map_for_write(std::string_view lease_id);
    // Requires the exact committed descriptor; verifies its content again before
    // returning a read-only view. Producers must cease writes before committing.
    [[nodiscard]] Result<SharedArtifactMapping> map_for_read(const ArtifactDescriptor& descriptor);
    [[nodiscard]] Status commit(const SharedArtifactCommitRequest& request);
    [[nodiscard]] Result<ArtifactDescriptor> descriptor_for_lease(std::string_view lease_id) const;
    [[nodiscard]] Status release(std::string_view lease_id);
    [[nodiscard]] SharedArtifactStats stats() const;

    void cleanup_expired();
    void shutdown();

private:
    std::shared_ptr<void> state_;
};

[[nodiscard]] Status validate_shared_artifact_allocation_request(
    const SharedArtifactAllocationRequest& request,
    const SharedArtifactBudget& budget,
    const SharedArtifactStats& stats);

[[nodiscard]] bool is_shared_memory_descriptor(
    const ArtifactDescriptor& descriptor) noexcept;

// Validate descriptor layout identity before opening a worker-visible mapping.
[[nodiscard]] Status validate_shared_artifact_layout(const ArtifactDescriptor& descriptor);

[[nodiscard]] Result<SharedArtifactMapping> map_named_shared_artifact_for_write(
    std::string_view shared_name,
    std::size_t bytes);

[[nodiscard]] Result<SharedArtifactMapping> map_named_shared_artifact_for_read(
    std::string_view shared_name,
    std::size_t bytes);

[[nodiscard]] std::map<std::string, std::string> shared_artifact_snapshot_attributes(
    const ArtifactDescriptor& descriptor,
    std::string_view prefix = "artifact");

}  // namespace openocean::artifact
