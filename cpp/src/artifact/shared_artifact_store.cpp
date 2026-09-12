#include "openocean/artifact/shared_artifact_store.hpp"

#include "openocean/hashing/hash_builder.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace openocean::artifact {

SharedArtifactMapping make_shared_artifact_mapping(std::uint8_t* data,
                                                   std::size_t size,
                                                   std::shared_ptr<void> handle) noexcept;

namespace {

[[nodiscard]] Status shared_error(ErrorCode code,
                                  std::string message,
                                  std::string field_path,
                                  std::string suggestion) {
    return Status::Error(code,
                         std::move(message),
                         "artifact.shared_store",
                         {},
                         {},
                         std::move(field_path),
                         std::move(suggestion));
}

[[nodiscard]] bool contains_nul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}

[[nodiscard]] bool token_char(char ch) noexcept {
    return (ch >= 'a' && ch <= 'z') ||
           (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9') ||
           ch == '_' || ch == '-' || ch == '.';
}

[[nodiscard]] std::string safe_token(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (const char ch : value) out.push_back(token_char(ch) ? ch : '_');
    if (out.empty()) out = "artifact";
    if (out.size() > 80U) out.resize(80U);
    return out;
}

[[nodiscard]] bool valid_identity(std::string_view value) noexcept {
    return !value.empty() &&
           !contains_nul(value) &&
           std::all_of(value.begin(), value.end(), token_char);
}

[[nodiscard]] std::string shape_to_string(const std::vector<std::uint64_t>& shape) {
    std::ostringstream out;
    out << "[";
    for (std::size_t i = 0; i < shape.size(); ++i) {
        if (i != 0U) out << ",";
        out << shape[i];
    }
    out << "]";
    return out.str();
}

[[nodiscard]] std::uint64_t now_millis() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

#ifdef _WIN32
class SharedHandle {
public:
    explicit SharedHandle(HANDLE handle) noexcept : handle_(handle) {}
    ~SharedHandle() {
        if (handle_ != nullptr) CloseHandle(handle_);
    }

    SharedHandle(const SharedHandle&) = delete;
    SharedHandle& operator=(const SharedHandle&) = delete;

    [[nodiscard]] HANDLE get() const noexcept { return handle_; }

private:
    HANDLE handle_ = nullptr;
};
#else
class SharedHandle {
public:
    [[nodiscard]] int get() const noexcept { return -1; }
};
#endif

struct AllocationRecord {
    SharedArtifactAllocation allocation;
    std::shared_ptr<SharedHandle> handle;
    std::size_t bytes = 0;
    bool committed = false;
    std::string run_id;
    std::string node_id;
};

struct StoreState {
    StoreState(SharedArtifactBudget budget_in, std::uint64_t generation_in)
        : budget(std::move(budget_in)), generation(generation_in) {}

    mutable std::mutex mutex;
    SharedArtifactBudget budget;
    std::uint64_t generation = 1;
    std::uint64_t next_id = 1;
    std::unordered_map<std::string, AllocationRecord> by_lease;
    std::unordered_map<std::string, std::string> lease_by_name;
    std::size_t total_bytes = 0;
    std::size_t peak_bytes = 0;
};

enum class MappingAccess : std::uint8_t {
    kRead,
    kWrite,
};

[[nodiscard]] std::shared_ptr<StoreState> state_from(const std::shared_ptr<void>& ptr) {
    return std::static_pointer_cast<StoreState>(ptr);
}

[[nodiscard]] std::size_t bytes_for_locked(const StoreState& state,
                                           std::string_view run_id,
                                           std::string_view node_id) {
    std::size_t total = 0;
    for (const auto& [_, record] : state.by_lease) {
        if (record.run_id == run_id && (node_id.empty() || record.node_id == node_id)) {
            total += record.bytes;
        }
    }
    return total;
}

[[nodiscard]] Status enforce_budget_locked(const StoreState& state,
                                           const SharedArtifactAllocationRequest& request) {
    if (state.budget.max_total_bytes > 0U &&
        request.bytes > state.budget.max_total_bytes - state.total_bytes) {
        return shared_error(ErrorCode::kResourceExhausted,
                            "shared artifact store total budget exceeded",
                            "bytes",
                            "Reduce artifact size or increase SharedArtifactBudget::max_total_bytes.");
    }
    if (state.budget.max_run_bytes > 0U &&
        request.bytes > state.budget.max_run_bytes -
                            bytes_for_locked(state, request.run_id, "")) {
        return shared_error(ErrorCode::kResourceExhausted,
                            "shared artifact store run budget exceeded",
                            "run_id",
                            "Reduce per-run shared artifacts or increase max_run_bytes.");
    }
    if (state.budget.max_node_bytes > 0U &&
        request.bytes > state.budget.max_node_bytes -
                            bytes_for_locked(state, request.run_id, request.node_id)) {
        return shared_error(ErrorCode::kResourceExhausted,
                            "shared artifact store node budget exceeded",
                            "node_id",
                            "Reduce per-node shared artifacts or increase max_node_bytes.");
    }
    return Status::Ok();
}

[[nodiscard]] ArtifactDescriptor descriptor_for_request(
    const SharedArtifactAllocationRequest& request,
    std::string shared_name,
    std::uint64_t generation,
    std::uint64_t sequence) {
    ArtifactDescriptor descriptor;
    descriptor.artifact.artifact_id = request.artifact_id;
    descriptor.artifact.schema_id = request.schema_id;
    descriptor.artifact.schema_version = request.schema_version;
    descriptor.artifact.media_type = request.media_type;
    descriptor.artifact.artifact_uri = std::string("shm://") + shared_name;
    descriptor.artifact.digest = std::string("pending:") + std::to_string(generation) + ":" +
                                 std::to_string(sequence);
    descriptor.artifact.size_bytes = static_cast<std::uint64_t>(request.bytes);
    descriptor.artifact.producer_node_id = request.node_id;
    descriptor.artifact.producer_plugin_id = request.producer_plugin_id;
    descriptor.artifact.producer_plugin_version = request.producer_plugin_version;
    descriptor.transport.kind = ArtifactTransportKind::kSharedMemory;
    descriptor.transport.root_id = std::string(kSharedArtifactRootId);
    descriptor.transport.path.clear();
    descriptor.transport.content_encoding = "binary";
    descriptor.transport.mmap_hint = true;
    descriptor.transport.attributes["name"] = std::move(shared_name);
    descriptor.transport.attributes["offset"] = "0";
    descriptor.transport.attributes["bytes"] = std::to_string(request.bytes);
    descriptor.transport.attributes["generation"] = std::to_string(generation);
    descriptor.transport.attributes["sequence"] = std::to_string(sequence);
    descriptor.transport.attributes["ephemeral"] = request.ephemeral ? "true" : "false";
    descriptor.attributes["dtype"] = request.dtype;
    descriptor.attributes["shape"] = shape_to_string(request.shape);
    descriptor.attributes["layout"] = request.layout;
    descriptor.attributes["run_id"] = request.run_id;
    descriptor.attributes["node_id"] = request.node_id;
    return descriptor;
}

[[nodiscard]] Result<std::shared_ptr<SharedHandle>> create_mapping_handle(
    std::string_view name,
    std::size_t bytes) {
    if (bytes == 0U) {
        return Result<std::shared_ptr<SharedHandle>>::Error(shared_error(
            ErrorCode::kInvalidArgument,
            "shared artifact allocation size must be positive",
            "bytes",
            "Request at least one byte."));
    }
#ifdef _WIN32
    if (bytes > static_cast<std::size_t>(std::numeric_limits<DWORD>::max())) {
        return Result<std::shared_ptr<SharedHandle>>::Error(shared_error(
            ErrorCode::kResourceExhausted,
            "single shared artifact allocation exceeds Windows v1 limit",
            "bytes",
            "Split very large artifacts into chunks for v1."));
    }
    const DWORD high = 0;
    const DWORD low = static_cast<DWORD>(bytes);
    const auto handle = CreateFileMappingA(INVALID_HANDLE_VALUE,
                                           nullptr,
                                           PAGE_READWRITE,
                                           high,
                                           low,
                                           std::string(name).c_str());
    if (handle == nullptr) {
        return Result<std::shared_ptr<SharedHandle>>::Error(shared_error(
            ErrorCode::kIoError,
            "failed to create shared artifact mapping",
            "shared_name",
            "Check OS shared memory limits and retry."));
    }
    return Result<std::shared_ptr<SharedHandle>>::Ok(std::make_shared<SharedHandle>(handle));
#else
    (void)name;
    (void)bytes;
    return Result<std::shared_ptr<SharedHandle>>::Error(shared_error(
        ErrorCode::kNotImplemented,
        "shared artifact memory is not implemented on this platform yet",
        "platform",
        "Use file artifacts or add shm_open/mmap support."));
#endif
}

[[nodiscard]] Result<SharedArtifactMapping> map_handle(
    const std::shared_ptr<SharedHandle>& handle,
    std::size_t bytes,
    MappingAccess access = MappingAccess::kWrite) {
    if (handle == nullptr || bytes == 0U) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kInvalidArgument,
            "shared artifact handle is invalid",
            "lease_id",
            "Allocate a live shared artifact before mapping."));
    }
#ifdef _WIN32
    const DWORD desired_access = access == MappingAccess::kRead
        ? FILE_MAP_READ
        : FILE_MAP_ALL_ACCESS;
    auto* view = static_cast<std::uint8_t*>(
        MapViewOfFile(handle->get(), desired_access, 0, 0, bytes));
    if (view == nullptr) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kIoError,
            "failed to map shared artifact memory",
            "shared_name",
            "Check OS shared memory limits and retry."));
    }
    return Result<SharedArtifactMapping>::Ok(
        make_shared_artifact_mapping(view, bytes, std::static_pointer_cast<void>(handle)));
#else
    (void)handle;
    (void)bytes;
    (void)access;
    return Result<SharedArtifactMapping>::Error(shared_error(
        ErrorCode::kNotImplemented,
        "shared artifact memory mapping is not implemented on this platform yet",
        "platform",
        "Use file artifacts or add shm_open/mmap support."));
#endif
}

void secure_zero_mapping(const std::shared_ptr<SharedHandle>& handle, std::size_t bytes) noexcept {
    if (handle == nullptr || bytes == 0U) return;
#ifdef _WIN32
    auto* view = static_cast<std::uint8_t*>(
        MapViewOfFile(handle->get(), FILE_MAP_ALL_ACCESS, 0, 0, bytes));
    if (view != nullptr) {
        SecureZeroMemory(view, bytes);
        UnmapViewOfFile(view);
    }
#else
    (void)handle;
    (void)bytes;
#endif
}

}  // namespace

SharedArtifactMapping::SharedArtifactMapping(std::uint8_t* data,
                                             std::size_t size,
                                             std::shared_ptr<void> handle) noexcept
    : data_(data), size_(size), handle_(std::move(handle)) {}

SharedArtifactMapping make_shared_artifact_mapping(std::uint8_t* data,
                                                   std::size_t size,
                                                   std::shared_ptr<void> handle) noexcept {
    return SharedArtifactMapping(data, size, std::move(handle));
}

SharedArtifactMapping::~SharedArtifactMapping() { reset(); }

SharedArtifactMapping::SharedArtifactMapping(SharedArtifactMapping&& other) noexcept
    : data_(other.data_), size_(other.size_), handle_(std::move(other.handle_)) {
    other.data_ = nullptr;
    other.size_ = 0;
}

SharedArtifactMapping& SharedArtifactMapping::operator=(
    SharedArtifactMapping&& other) noexcept {
    if (this != &other) {
        reset();
        data_ = other.data_;
        size_ = other.size_;
        handle_ = std::move(other.handle_);
        other.data_ = nullptr;
        other.size_ = 0;
    }
    return *this;
}

void SharedArtifactMapping::reset() noexcept {
#ifdef _WIN32
    if (data_ != nullptr) UnmapViewOfFile(data_);
#endif
    data_ = nullptr;
    size_ = 0;
    handle_.reset();
}

SharedArtifactStore::SharedArtifactStore(SharedArtifactBudget budget,
                                         std::uint64_t generation)
    : state_(std::make_shared<StoreState>(std::move(budget), generation == 0U ? 1U : generation)) {}

SharedArtifactStore::~SharedArtifactStore() { shutdown(); }

Result<SharedArtifactAllocation> SharedArtifactStore::allocate(
    const SharedArtifactAllocationRequest& request) {
    auto state = state_from(state_);
    if (state == nullptr) {
        return Result<SharedArtifactAllocation>::Error(shared_error(
            ErrorCode::kRuntimeError,
            "shared artifact store is shut down",
            "store",
            "Create a new SharedArtifactStore for the run."));
    }
    cleanup_expired();
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        SharedArtifactStats snapshot;
        snapshot.total_bytes = state->total_bytes;
        snapshot.peak_bytes = state->peak_bytes;
        snapshot.generation = state->generation;
        snapshot.active_allocations = state->by_lease.size();
        auto validation = validate_shared_artifact_allocation_request(
            request, state->budget, snapshot);
        if (!validation.ok()) return Result<SharedArtifactAllocation>::Error(std::move(validation));

        auto budget_status = enforce_budget_locked(*state, request);
        if (!budget_status.ok()) return Result<SharedArtifactAllocation>::Error(std::move(budget_status));

        const auto sequence = state->next_id++;
        const auto shared_name = "Local\\OpenOcean_" +
            std::to_string(state->generation) + "_" +
            std::to_string(now_millis()) + "_" +
            std::to_string(sequence) + "_" +
            safe_token(request.run_id) + "_" +
            safe_token(request.node_id) + "_" +
            safe_token(request.artifact_id);
        auto handle = create_mapping_handle(shared_name, request.bytes);
        if (handle.is_error()) return Result<SharedArtifactAllocation>::Error(handle.status());

        const auto lease_id = std::to_string(state->generation) + ":" +
            std::to_string(sequence) + ":" + safe_token(request.run_id);
        SharedArtifactAllocation allocation;
        allocation.descriptor = descriptor_for_request(
            request, shared_name, state->generation, sequence);
        allocation.lease_id = lease_id;
        allocation.shared_name = shared_name;
        allocation.bytes = request.bytes;
        allocation.expires_at = std::chrono::steady_clock::now() + request.lease_ttl;

        AllocationRecord record;
        record.allocation = allocation;
        record.handle = handle.value();
        record.bytes = request.bytes;
        record.run_id = request.run_id;
        record.node_id = request.node_id;
        state->total_bytes += request.bytes;
        state->peak_bytes = std::max(state->peak_bytes, state->total_bytes);
        state->lease_by_name.emplace(shared_name, lease_id);
        state->by_lease.emplace(lease_id, std::move(record));
        return Result<SharedArtifactAllocation>::Ok(std::move(allocation));
    }
}

Result<SharedArtifactMapping> SharedArtifactStore::map_for_write(std::string_view lease_id) {
    auto state = state_from(state_);
    if (state == nullptr) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kRuntimeError,
            "shared artifact store is shut down",
            "store",
            "Create a new SharedArtifactStore for the run."));
    }
    cleanup_expired();
    std::lock_guard<std::mutex> lock(state->mutex);
    const auto it = state->by_lease.find(std::string(lease_id));
    if (it == state->by_lease.end()) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kFileNotFound,
            "shared artifact lease is unknown",
            "lease_id",
            "Use the lease_id returned by SharedArtifactStore::allocate."));
    }
    if (it->second.committed) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kInvalidArgument,
            "shared artifact lease is already committed",
            "lease_id",
            "Map committed artifacts for read instead of write."));
    }
    return map_handle(it->second.handle, it->second.bytes);
}

Result<SharedArtifactMapping> SharedArtifactStore::map_for_read(
    const ArtifactDescriptor& descriptor) {
    if (!is_shared_memory_descriptor(descriptor)) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kInvalidArgument,
            "artifact descriptor is not shared_memory",
            "transport.kind",
            "Use a shared_memory artifact descriptor."));
    }
    auto state = state_from(state_);
    if (state == nullptr) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kRuntimeError,
            "shared artifact store is shut down",
            "store",
            "Keep the store alive while reading shared artifacts."));
    }
    cleanup_expired();
    const auto name_it = descriptor.transport.attributes.find("name");
    if (name_it == descriptor.transport.attributes.end()) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kFieldMissing,
            "shared artifact descriptor is missing name",
            "transport.attributes.name",
            "Use descriptors returned by SharedArtifactStore."));
    }
    std::lock_guard<std::mutex> lock(state->mutex);
    const auto lease_it = state->lease_by_name.find(name_it->second);
    if (lease_it == state->lease_by_name.end()) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kFileNotFound,
            "shared artifact name is unknown to this store",
            "transport.attributes.name",
            "Read the artifact before its lease is released or materialize it."));
    }
    const auto record_it = state->by_lease.find(lease_it->second);
    if (record_it == state->by_lease.end() || !record_it->second.committed) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kMissingDependency,
            "shared artifact is not committed",
            "transport.attributes.name",
            "Commit the artifact before exposing it to downstream nodes."));
    }
    return map_handle(record_it->second.handle,
                      record_it->second.bytes,
                      MappingAccess::kRead);
}

Status SharedArtifactStore::commit(const SharedArtifactCommitRequest& request) {
    if (request.lease_id.empty() || contains_nul(request.lease_id)) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact commit lease_id is invalid",
                            "lease_id",
                            "Use the lease_id returned by allocation.");
    }
    if (request.digest.empty() || contains_nul(request.digest)) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact commit digest is invalid",
                            "digest",
                            "Provide a stable digest after writing bytes.");
    }
    auto state = state_from(state_);
    if (state == nullptr) {
        return shared_error(ErrorCode::kRuntimeError,
                            "shared artifact store is shut down",
                            "store",
                            "Create a new SharedArtifactStore for the run.");
    }
    std::lock_guard<std::mutex> lock(state->mutex);
    const auto it = state->by_lease.find(request.lease_id);
    if (it == state->by_lease.end()) {
        return shared_error(ErrorCode::kFileNotFound,
                            "shared artifact lease is unknown",
                            "lease_id",
                            "Use a live lease_id.");
    }
    if (request.bytes_written != it->second.bytes) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact commit size does not match allocation",
                            "bytes_written",
                            "Commit exactly the allocated byte count for v1.");
    }
    constexpr std::string_view kVerifiedDigestPrefix = "openocean-hash256:";
    if (request.digest.starts_with(kVerifiedDigestPrefix)) {
        const auto expected = request.digest.substr(kVerifiedDigestPrefix.size());
        if (expected.size() != hashing::Digest::kSize * 2U) {
            return shared_error(ErrorCode::kInvalidArgument,
                                "shared artifact verified digest has invalid length",
                                "digest",
                                "Provide openocean-hash256 followed by exactly 64 hex characters.");
        }
        auto mapping = map_handle(it->second.handle,
                                  it->second.bytes,
                                  MappingAccess::kRead);
        if (mapping.is_error()) return mapping.status();
        hashing::HashBuilder hash;
        hash.update(mapping.value().data(), mapping.value().size());
        if (hash.finalize().to_hex() != expected) {
            return shared_error(ErrorCode::kInvalidArgument,
                                "shared artifact digest does not match mapped bytes",
                                "digest",
                                "Recompute the digest after writing the complete artifact.");
        }
    }
    it->second.committed = true;
    it->second.allocation.descriptor.artifact.digest = request.digest;
    return Status::Ok();
}

Result<ArtifactDescriptor> SharedArtifactStore::descriptor_for_lease(
    std::string_view lease_id) const {
    auto state = state_from(state_);
    if (state == nullptr) {
        return Result<ArtifactDescriptor>::Error(shared_error(
            ErrorCode::kRuntimeError,
            "shared artifact store is shut down",
            "store",
            "Keep the store alive while reading committed descriptors."));
    }
    std::lock_guard<std::mutex> lock(state->mutex);
    const auto it = state->by_lease.find(std::string(lease_id));
    if (it == state->by_lease.end()) {
        return Result<ArtifactDescriptor>::Error(shared_error(
            ErrorCode::kFileNotFound,
            "shared artifact lease is unknown",
            "lease_id",
            "Use a live lease_id."));
    }
    if (!it->second.committed) {
        return Result<ArtifactDescriptor>::Error(shared_error(
            ErrorCode::kMissingDependency,
            "shared artifact is not committed",
            "lease_id",
            "Commit the artifact before publishing its descriptor."));
    }
    return Result<ArtifactDescriptor>::Ok(it->second.allocation.descriptor);
}

Status SharedArtifactStore::release(std::string_view lease_id) {
    auto state = state_from(state_);
    if (state == nullptr) return Status::Ok();
    std::lock_guard<std::mutex> lock(state->mutex);
    const auto it = state->by_lease.find(std::string(lease_id));
    if (it == state->by_lease.end()) return Status::Ok();
    secure_zero_mapping(it->second.handle, it->second.bytes);
    state->lease_by_name.erase(it->second.allocation.shared_name);
    state->total_bytes -= std::min(state->total_bytes, it->second.bytes);
    state->by_lease.erase(it);
    return Status::Ok();
}

SharedArtifactStats SharedArtifactStore::stats() const {
    auto state = state_from(state_);
    SharedArtifactStats stats;
    if (state == nullptr) return stats;
    std::lock_guard<std::mutex> lock(state->mutex);
    stats.active_allocations = state->by_lease.size();
    for (const auto& [_, record] : state->by_lease) {
        if (record.committed) ++stats.committed_allocations;
    }
    stats.total_bytes = state->total_bytes;
    stats.peak_bytes = state->peak_bytes;
    stats.generation = state->generation;
    return stats;
}

void SharedArtifactStore::cleanup_expired() {
    auto state = state_from(state_);
    if (state == nullptr) return;
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::string> expired;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        for (const auto& [lease, record] : state->by_lease) {
            if (record.allocation.expires_at <= now) expired.push_back(lease);
        }
    }
    for (const auto& lease : expired) (void)release(lease);
}

void SharedArtifactStore::shutdown() {
    auto state = state_from(state_);
    if (state == nullptr) return;
    std::vector<std::string> leases;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        leases.reserve(state->by_lease.size());
        for (const auto& [lease, _] : state->by_lease) leases.push_back(lease);
    }
    for (const auto& lease : leases) (void)release(lease);
}

Status validate_shared_artifact_allocation_request(
    const SharedArtifactAllocationRequest& request,
    const SharedArtifactBudget&,
    const SharedArtifactStats&) {
    if (!valid_identity(request.run_id)) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact run_id is invalid",
                            "run_id",
                            "Use a non-empty run id with alnum, dot, dash, or underscore.");
    }
    if (!valid_identity(request.node_id)) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact node_id is invalid",
                            "node_id",
                            "Use a non-empty node id with alnum, dot, dash, or underscore.");
    }
    if (!valid_identity(request.artifact_id)) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact artifact_id is invalid",
                            "artifact_id",
                            "Use a stable artifact id with alnum, dot, dash, or underscore.");
    }
    if (request.schema_id.empty() || contains_nul(request.schema_id) ||
        request.schema_version.empty() || contains_nul(request.schema_version) ||
        request.media_type.empty() || contains_nul(request.media_type)) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact schema metadata is invalid",
                            "schema",
                            "Provide schema_id, schema_version, and media_type without NUL bytes.");
    }
    if (request.bytes == 0U) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact bytes must be positive",
                            "bytes",
                            "Request at least one byte.");
    }
    if (request.lease_ttl <= std::chrono::milliseconds::zero()) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact lease_ttl must be positive",
                            "lease_ttl",
                            "Use a positive lease TTL.");
    }
    if (contains_nul(request.dtype) || contains_nul(request.layout)) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact layout metadata contains NUL",
                            "layout",
                            "Remove embedded NUL bytes from dtype/layout.");
    }
    for (const auto dim : request.shape) {
        if (dim == 0U) {
            return shared_error(ErrorCode::kInvalidArgument,
                                "shared artifact shape dimensions must be positive",
                                "shape",
                                "Use positive dimensions or omit shape for opaque bytes.");
        }
    }
    return Status::Ok();
}

bool is_shared_memory_descriptor(const ArtifactDescriptor& descriptor) noexcept {
    return descriptor.transport.kind == ArtifactTransportKind::kSharedMemory;
}

Result<SharedArtifactMapping> map_named_shared_artifact_for_write(
    std::string_view shared_name,
    std::size_t bytes) {
    constexpr std::string_view kExpectedPrefix = "Local\\OpenOcean_";
    if (!shared_name.starts_with(kExpectedPrefix) || contains_nul(shared_name) ||
        bytes == 0U) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kInvalidArgument,
            "external shared artifact mapping identity is invalid",
            "shared_name",
            "Use the bounded shared_name and byte count returned by the Framework allocator."));
    }
#ifdef _WIN32
    const auto raw_handle = OpenFileMappingA(FILE_MAP_ALL_ACCESS,
                                             FALSE,
                                             std::string(shared_name).c_str());
    if (raw_handle == nullptr) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kIoError,
            "failed to open Framework shared artifact mapping",
            "shared_name",
            "Keep the allocation lease alive until the worker commits it."));
    }
    auto handle = std::make_shared<SharedHandle>(raw_handle);
    return map_handle(handle, bytes, MappingAccess::kWrite);
#else
    (void)shared_name;
    (void)bytes;
    return Result<SharedArtifactMapping>::Error(shared_error(
        ErrorCode::kNotImplemented,
        "external shared artifact mapping is not implemented on this platform",
        "platform",
        "Use the Windows worker lane or add POSIX shm_open/mmap support."));
#endif
}

Result<SharedArtifactMapping> map_named_shared_artifact_for_read(
    std::string_view shared_name,
    std::size_t bytes) {
    constexpr std::string_view kExpectedPrefix = "Local\\OpenOcean_";
    if (!shared_name.starts_with(kExpectedPrefix) || contains_nul(shared_name) ||
        bytes == 0U) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kInvalidArgument,
            "external shared artifact mapping identity is invalid",
            "shared_name",
            "Use the descriptor returned by the Framework shared artifact store."));
    }
#ifdef _WIN32
    const auto raw_handle = OpenFileMappingA(FILE_MAP_READ,
                                             FALSE,
                                             std::string(shared_name).c_str());
    if (raw_handle == nullptr) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kIoError,
            "failed to open Framework shared artifact mapping for read",
            "shared_name",
            "Keep the producer artifact lease alive until downstream consumers finish."));
    }
    auto handle = std::make_shared<SharedHandle>(raw_handle);
    return map_handle(handle, bytes, MappingAccess::kRead);
#else
    (void)shared_name;
    (void)bytes;
    return Result<SharedArtifactMapping>::Error(shared_error(
        ErrorCode::kNotImplemented,
        "external shared artifact read mapping is not implemented on this platform",
        "platform",
        "Use the Windows worker lane or add POSIX shm_open/mmap support."));
#endif
}

std::map<std::string, std::string> shared_artifact_snapshot_attributes(
    const ArtifactDescriptor& descriptor,
    std::string_view prefix) {
    auto attrs = artifact_snapshot_attributes(descriptor, prefix);
    const std::string p(prefix);
    for (const auto& [key, value] : descriptor.transport.attributes) {
        attrs[p + ".transport." + key] = value;
    }
    for (const auto& [key, value] : descriptor.attributes) {
        attrs[p + ".attribute." + key] = value;
    }
    return attrs;
}

}  // namespace openocean::artifact
