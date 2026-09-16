#include "openocean/artifact/shared_artifact_store.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <limits>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <utility>

#include "openocean/hashing/hash_builder.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <iterator>

namespace openocean::artifact {

SharedArtifactMapping make_shared_artifact_mapping(std::uint8_t* data, std::size_t size,
                                                   std::shared_ptr<void> handle,
                                                   std::size_t offset) noexcept;

namespace {

[[nodiscard]] Status shared_error(ErrorCode code, std::string message, std::string field_path,
                                  std::string suggestion) {
    return Status::Error(code, std::move(message), "artifact.shared_store", {}, {},
                         std::move(field_path), std::move(suggestion));
}

[[nodiscard]] bool contains_nul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}

[[nodiscard]] bool token_char(char ch) noexcept {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
           ch == '_' || ch == '-' || ch == '.';
}

[[nodiscard]] std::string safe_token(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    std::transform(value.begin(), value.end(), std::back_inserter(out),
                   [](char ch) { return token_char(ch) ? ch : '_'; });
    if (out.empty()) out = "artifact";
    if (out.size() > 80U) out.resize(80U);
    return out;
}

[[nodiscard]] bool valid_identity(std::string_view value) noexcept {
    return !value.empty() && !contains_nul(value) &&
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

// Fixed little-endian encoding, independent of C++ padding or platform ABI.
// Header integrity detects corrupt metadata; it is not hostile-code authentication.
using LayoutHeader = std::array<std::uint8_t, kSharedArtifactHeaderBytes>;
constexpr std::array<std::uint8_t, 8> kLayoutMagic{'O', 'O', 'S', 'H', 'M', '0', '0', '2'};
void put_u64(LayoutHeader& header, std::size_t offset, std::uint64_t value) {
    for (std::size_t i = 0; i < 8; ++i)
        header[offset + i] = static_cast<std::uint8_t>(value >> (8U * i));
}
std::uint64_t get_u64(const LayoutHeader& header, std::size_t offset) {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 8; ++i)
        value |= static_cast<std::uint64_t>(header[offset + i]) << (8U * i);
    return value;
}
std::uint64_t header_checksum(const LayoutHeader& header) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (std::size_t i = 0; i < 56; ++i) {
        hash ^= header[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}
LayoutHeader layout_header(std::size_t bytes, std::uint64_t generation) {
    LayoutHeader header{};
    std::copy(kLayoutMagic.begin(), kLayoutMagic.end(), header.begin());
    put_u64(header, 8, 2);
    put_u64(header, 16, kSharedArtifactHeaderBytes);
    put_u64(header, 24, bytes);
    put_u64(header, 32, generation);
    put_u64(header, 40, ~static_cast<std::uint64_t>(bytes));
    put_u64(header, 48, ~generation);
    put_u64(header, 56, header_checksum(header));
    return header;
}
std::uint64_t generation_from_name(std::string_view name) {
    constexpr std::string_view prefix = "Local\\OpenOcean_";
    if (!name.starts_with(prefix)) return 0;
    const auto digits = name.substr(prefix.size());
    const auto end = digits.find('_');
    if (end == std::string_view::npos) return 0;
    std::uint64_t generation = 0;
    const auto parsed = std::from_chars(digits.data(), digits.data() + end, generation);
    return parsed.ec == std::errc{} && parsed.ptr == digits.data() + end ? generation : 0;
}

struct BudgetReservation {
    BudgetReservation(std::shared_ptr<SharedArtifactBudgetLedger> ledger_in, std::size_t bytes_in)
        : ledger(std::move(ledger_in)),
          bytes(bytes_in),
          reserved(!ledger || ledger->try_reserve(bytes)) {}
    ~BudgetReservation() {
        if (ledger && reserved) ledger->release(bytes);
    }
    std::shared_ptr<SharedArtifactBudgetLedger> ledger;
    std::size_t bytes;
    bool reserved;
};

#ifdef _WIN32
class SharedHandle {
public:
    std::shared_ptr<BudgetReservation> reservation;
    explicit SharedHandle(HANDLE handle) noexcept : handle_(handle) {}
    ~SharedHandle() {
        if (handle_ != nullptr) CloseHandle(handle_);
    }

    SharedHandle(const SharedHandle&) = delete;
    SharedHandle& operator=(const SharedHandle&) = delete;

    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    static void unlink() noexcept {}

private:
    HANDLE handle_ = nullptr;
};
#else
class SharedHandle {
public:
    std::shared_ptr<BudgetReservation> reservation;
    explicit SharedHandle(int handle, std::string owned_name = {}) noexcept
        : handle_(handle), owned_name_(std::move(owned_name)) {}
    ~SharedHandle() {
        unlink();
        if (handle_ >= 0) ::close(handle_);
    }
    SharedHandle(const SharedHandle&) = delete;
    SharedHandle& operator=(const SharedHandle&) = delete;
    [[nodiscard]] int get() const noexcept { return handle_; }
    void unlink() noexcept {
        if (!owned_name_.empty()) {
            ::shm_unlink(owned_name_.c_str());
            owned_name_.clear();
        }
    }

private:
    int handle_ = -1;
    std::string owned_name_;
};
#endif

struct AllocationRecord {
    std::shared_ptr<std::mutex> operation_mutex = std::make_shared<std::mutex>();
    SharedArtifactAllocation allocation;
    std::shared_ptr<SharedHandle> handle;
    std::size_t bytes = 0;
    std::size_t reserved_bytes = 0;
    bool committed = false;
    std::string content_hash;
    std::string run_id;
    std::string node_id;
};

struct StoreState {
    StoreState(SharedArtifactBudget budget_in, std::uint64_t generation_in,
               std::shared_ptr<SharedArtifactBudgetLedger> ledger_in)
        : budget(std::move(budget_in)), ledger(std::move(ledger_in)), generation(generation_in) {}

    mutable std::mutex mutex;
    SharedArtifactBudget budget;
    std::shared_ptr<SharedArtifactBudgetLedger> ledger;
    std::uint64_t generation = 1;
    std::uint64_t next_id = 1;
    const std::uint64_t instance_id = [] {
        static std::atomic<std::uint64_t> next{1};
        return next.fetch_add(1, std::memory_order_relaxed);
    }();
    bool closed = false;
    std::unordered_map<std::string, AllocationRecord> by_lease;
    std::unordered_map<std::string, std::string> lease_by_name;
    std::size_t total_bytes = 0;
    std::size_t peak_bytes = 0;
    std::size_t reserved_bytes = 0;
    std::size_t peak_reserved_bytes = 0;
};

enum class MappingAccess : std::uint8_t {
    kRead,
    kWrite,
};

[[nodiscard]] std::shared_ptr<StoreState> state_from(const std::shared_ptr<void>& ptr) {
    return std::static_pointer_cast<StoreState>(ptr);
}

[[nodiscard]] std::size_t bytes_for_locked(const StoreState& state, std::string_view run_id,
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
        return shared_error(
            ErrorCode::kResourceExhausted, "shared artifact store total budget exceeded", "bytes",
            "Reduce artifact size or increase SharedArtifactBudget::max_total_bytes.");
    }
    if (state.budget.max_run_bytes > 0U &&
        request.bytes > state.budget.max_run_bytes - bytes_for_locked(state, request.run_id, "")) {
        return shared_error(ErrorCode::kResourceExhausted,
                            "shared artifact store run budget exceeded", "run_id",
                            "Reduce per-run shared artifacts or increase max_run_bytes.");
    }
    if (state.budget.max_node_bytes > 0U &&
        request.bytes > state.budget.max_node_bytes -
                            bytes_for_locked(state, request.run_id, request.node_id)) {
        return shared_error(ErrorCode::kResourceExhausted,
                            "shared artifact store node budget exceeded", "node_id",
                            "Reduce per-node shared artifacts or increase max_node_bytes.");
    }
    return Status::Ok();
}

[[nodiscard]] ArtifactDescriptor descriptor_for_request(
    const SharedArtifactAllocationRequest& request, std::string shared_name,
    std::uint64_t generation, std::uint64_t sequence) {
    ArtifactDescriptor descriptor;
    descriptor.artifact.artifact_id = request.artifact_id;
    descriptor.artifact.schema_id = request.schema_id;
    descriptor.artifact.schema_version = request.schema_version;
    descriptor.artifact.media_type = request.media_type;
    descriptor.artifact.artifact_uri = std::string("shm://") + shared_name;
    descriptor.artifact.digest =
        std::string("pending:") + std::to_string(generation) + ":" + std::to_string(sequence);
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
    descriptor.transport.attributes["offset"] = std::to_string(kSharedArtifactHeaderBytes);
    descriptor.transport.attributes["layout_version"] = kSharedArtifactLayoutVersion;
    descriptor.transport.attributes["mapping_bytes"] =
        std::to_string(request.bytes + kSharedArtifactHeaderBytes);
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

[[nodiscard]] Result<std::shared_ptr<SharedHandle>> create_mapping_handle(std::string_view name,
                                                                          std::size_t bytes) {
    if (bytes == 0U) {
        return Result<std::shared_ptr<SharedHandle>>::Error(shared_error(
            ErrorCode::kInvalidArgument, "shared artifact allocation size must be positive",
            "bytes", "Request at least one byte."));
    }
#ifdef _WIN32
    if (bytes > static_cast<std::size_t>(std::numeric_limits<DWORD>::max())) {
        return Result<std::shared_ptr<SharedHandle>>::Error(
            shared_error(ErrorCode::kResourceExhausted,
                         "single shared artifact allocation exceeds Windows v1 limit", "bytes",
                         "Split very large artifacts into chunks for v1."));
    }
    const DWORD high = 0;
    const DWORD low = static_cast<DWORD>(bytes);
    const auto handle = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, high, low,
                                           std::string(name).c_str());
    if (handle == nullptr) {
        return Result<std::shared_ptr<SharedHandle>>::Error(
            shared_error(ErrorCode::kIoError, "failed to create shared artifact mapping",
                         "shared_name", "Check OS shared memory limits and retry."));
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(handle);
        return Result<std::shared_ptr<SharedHandle>>::Error(
            shared_error(ErrorCode::kIoError, "shared artifact mapping name already exists",
                         "shared_name", "Retry allocation with a fresh allocator identity."));
    }
    return Result<std::shared_ptr<SharedHandle>>::Ok(std::make_shared<SharedHandle>(handle));
#else
    if (bytes > static_cast<std::size_t>(std::numeric_limits<off_t>::max())) {
        return Result<std::shared_ptr<SharedHandle>>::Error(shared_error(
            ErrorCode::kResourceExhausted, "shared artifact size exceeds platform limit", "bytes",
            "Split the artifact into bounded chunks."));
    }
    // Keep wire identifiers backward compatible with existing workers. Only this backend
    // translates it to POSIX's single leading slash and slash-free identifier.
    const auto posix_name = "/" + std::string(name.substr(std::string_view("Local\\").size()));
    const int fd = ::shm_open(posix_name.c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) {
        return Result<std::shared_ptr<SharedHandle>>::Error(
            shared_error(ErrorCode::kIoError,
                         "failed to create shared artifact: " + std::string(std::strerror(errno)),
                         "shared_name", "Check OS shared memory limits and retry."));
    }
    auto handle = std::make_shared<SharedHandle>(fd, posix_name);
    if (::ftruncate(fd, static_cast<off_t>(bytes)) != 0) {
        return Result<std::shared_ptr<SharedHandle>>::Error(
            shared_error(ErrorCode::kIoError,
                         "failed to size shared artifact: " + std::string(std::strerror(errno)),
                         "bytes", "Check OS shared memory limits and retry."));
    }
    // Reserve backing pages before publishing the lease. Sparse shm otherwise
    // succeeds here and later delivers SIGBUS to a consumer when /dev/shm fills.
    const int reserved = ::posix_fallocate(fd, 0, static_cast<off_t>(bytes));
    if (reserved != 0) {
        return Result<std::shared_ptr<SharedHandle>>::Error(shared_error(
            ErrorCode::kResourceExhausted,
            "failed to reserve shared artifact: " + std::string(std::strerror(reserved)), "bytes",
            "Reduce artifact size or provision more shared memory."));
    }
    return Result<std::shared_ptr<SharedHandle>>::Ok(std::move(handle));
#endif
}

[[nodiscard]] Result<SharedArtifactMapping> map_handle(const std::shared_ptr<SharedHandle>& handle,
                                                       std::size_t bytes, MappingAccess access,
                                                       std::uint64_t generation,
                                                       bool initialize = false) {
    if (handle == nullptr || bytes == 0U || generation == 0U ||
        bytes > std::numeric_limits<std::size_t>::max() - kSharedArtifactHeaderBytes) {
        return Result<SharedArtifactMapping>::Error(
            shared_error(ErrorCode::kInvalidArgument, "shared artifact handle is invalid",
                         "lease_id", "Allocate a live shared artifact before mapping."));
    }
#ifdef _WIN32
    const DWORD desired_access =
        access == MappingAccess::kRead ? FILE_MAP_READ : FILE_MAP_ALL_ACCESS;
    auto* view = static_cast<std::uint8_t*>(
        MapViewOfFile(handle->get(), desired_access, 0, 0, bytes + kSharedArtifactHeaderBytes));
    if (view == nullptr) {
        return Result<SharedArtifactMapping>::Error(
            shared_error(ErrorCode::kIoError, "failed to map shared artifact memory", "shared_name",
                         "Check OS shared memory limits and retry."));
    }
#else
    struct stat info {};
    if (::fstat(handle->get(), &info) != 0 || info.st_size < 0 ||
        static_cast<std::uintmax_t>(info.st_size) !=
            static_cast<std::uintmax_t>(bytes + kSharedArtifactHeaderBytes)) {
        return Result<SharedArtifactMapping>::Error(
            shared_error(ErrorCode::kInvalidArgument, "shared artifact mapping size mismatch",
                         "bytes", "Use exactly the byte count from the allocation descriptor."));
    }
    const int protection = access == MappingAccess::kRead ? PROT_READ : PROT_READ | PROT_WRITE;
    void* mapped = ::mmap(nullptr, bytes + kSharedArtifactHeaderBytes, protection, MAP_SHARED,
                          handle->get(), 0);
    if (mapped == MAP_FAILED) {
        return Result<SharedArtifactMapping>::Error(
            shared_error(ErrorCode::kIoError,
                         "failed to map shared artifact: " + std::string(std::strerror(errno)),
                         "shared_name", "Check OS shared memory limits and retry."));
    }
    auto* view = static_cast<std::uint8_t*>(mapped);
#endif
    auto mapping = make_shared_artifact_mapping(view, bytes, std::static_pointer_cast<void>(handle),
                                                kSharedArtifactHeaderBytes);
    const auto expected = layout_header(bytes, generation);
    if (initialize) {
        std::memcpy(view, expected.data(), expected.size());
    } else {
        LayoutHeader actual{};
        std::memcpy(actual.data(), view, actual.size());
        if (get_u64(actual, 56) != header_checksum(actual) || actual != expected) {
            return Result<SharedArtifactMapping>::Error(shared_error(
                ErrorCode::kPluginVersionMismatch,
                "shared artifact layout, logical size or generation mismatch", "shared_layout",
                "Use a live openocean.shared.v2 allocation with its exact byte count and "
                "generation."));
        }
    }
    return Result<SharedArtifactMapping>::Ok(std::move(mapping));
}

void secure_zero_mapping(const std::shared_ptr<SharedHandle>& handle, std::size_t bytes) noexcept {
    bytes += kSharedArtifactHeaderBytes;
    if (handle == nullptr || bytes == 0U) return;
#ifdef _WIN32
    auto* view =
        static_cast<std::uint8_t*>(MapViewOfFile(handle->get(), FILE_MAP_ALL_ACCESS, 0, 0, bytes));
    if (view != nullptr) {
        SecureZeroMemory(view, bytes);
        UnmapViewOfFile(view);
    }
#else
    void* view = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, handle->get(), 0);
    if (view != MAP_FAILED) {
        std::memset(view, 0, bytes);
        ::munmap(view, bytes);
    }
#endif
}

}  // namespace

Result<std::size_t> shared_artifact_reserved_bytes(std::size_t payload_bytes) {
#ifdef _WIN32
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const auto page_bytes = static_cast<std::size_t>(info.dwPageSize);
#else
    const auto queried_page_bytes = ::sysconf(_SC_PAGESIZE);
    const auto page_bytes =
        queried_page_bytes > 0 ? static_cast<std::size_t>(queried_page_bytes) : 0;
#endif
    if (page_bytes == 0)
        return Result<std::size_t>::Error(
            shared_error(ErrorCode::kIoError, "cannot determine shared mapping page size", "bytes",
                         "Check operating system page-size support."));
    const auto maximum = std::numeric_limits<std::size_t>::max();
    if (payload_bytes == 0 || payload_bytes > maximum - kSharedArtifactHeaderBytes ||
        payload_bytes + kSharedArtifactHeaderBytes > maximum - (page_bytes - 1)) {
        return Result<std::size_t>::Error(shared_error(
            ErrorCode::kResourceExhausted, "shared artifact page reservation size is invalid",
            "bytes", "Use a positive, bounded payload size."));
    }
    const auto pages = (payload_bytes + kSharedArtifactHeaderBytes + page_bytes - 1) / page_bytes;
    return Result<std::size_t>::Ok(pages * page_bytes);
}

bool SharedArtifactBudgetLedger::try_reserve(std::size_t bytes) noexcept {
    auto current = bytes_.load(std::memory_order_relaxed);
    do {
        if (current > limit_ || bytes > limit_ - current) return false;
    } while (!bytes_.compare_exchange_weak(current, current + bytes));
    return true;
}

void SharedArtifactBudgetLedger::release(std::size_t bytes) noexcept {
    auto current = bytes_.load(std::memory_order_relaxed);
    while (!bytes_.compare_exchange_weak(current, current - std::min(current, bytes))) {
    }
}

SharedArtifactMapping::SharedArtifactMapping(std::uint8_t* data, std::size_t size,
                                             std::shared_ptr<void> handle,
                                             std::size_t offset) noexcept
    : data_(data), size_(size), offset_(offset), handle_(std::move(handle)) {}

SharedArtifactMapping make_shared_artifact_mapping(std::uint8_t* data, std::size_t size,
                                                   std::shared_ptr<void> handle,
                                                   std::size_t offset) noexcept {
    return SharedArtifactMapping(data, size, std::move(handle), offset);
}

SharedArtifactMapping::~SharedArtifactMapping() { reset(); }

SharedArtifactMapping::SharedArtifactMapping(SharedArtifactMapping&& other) noexcept
    : data_(other.data_),
      size_(other.size_),
      offset_(other.offset_),
      handle_(std::move(other.handle_)) {
    other.data_ = nullptr;
    other.size_ = 0;
}

SharedArtifactMapping& SharedArtifactMapping::operator=(SharedArtifactMapping&& other) noexcept {
    if (this != &other) {
        reset();
        data_ = other.data_;
        size_ = other.size_;
        offset_ = other.offset_;
        handle_ = std::move(other.handle_);
        other.data_ = nullptr;
        other.size_ = 0;
    }
    return *this;
}

void SharedArtifactMapping::reset() noexcept {
#ifdef _WIN32
    if (data_ != nullptr) UnmapViewOfFile(data_);
#else
    if (data_ != nullptr) ::munmap(data_, size_ + offset_);
#endif
    data_ = nullptr;
    size_ = 0;
    offset_ = 0;
    handle_.reset();
}

SharedArtifactStore::SharedArtifactStore(SharedArtifactBudget budget, std::uint64_t generation,
                                         std::shared_ptr<SharedArtifactBudgetLedger> ledger)
    : state_(std::make_shared<StoreState>(std::move(budget), generation == 0U ? 1U : generation,
                                          std::move(ledger))) {}

SharedArtifactStore::~SharedArtifactStore() { shutdown(); }

Result<SharedArtifactAllocation> SharedArtifactStore::allocate(
    const SharedArtifactAllocationRequest& request) {
    auto state = state_from(state_);
    if (state == nullptr) {
        return Result<SharedArtifactAllocation>::Error(
            shared_error(ErrorCode::kRuntimeError, "shared artifact store is shut down", "store",
                         "Create a new SharedArtifactStore for the run."));
    }
    cleanup_expired();
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->closed) {
            return Result<SharedArtifactAllocation>::Error(
                shared_error(ErrorCode::kRuntimeError, "shared artifact store is shut down",
                             "store", "Create a new store for subsequent runs."));
        }
        SharedArtifactStats snapshot;
        snapshot.total_bytes = state->total_bytes;
        snapshot.peak_bytes = state->peak_bytes;
        snapshot.generation = state->generation;
        snapshot.active_allocations = state->by_lease.size();
        auto validation =
            validate_shared_artifact_allocation_request(request, state->budget, snapshot);
        if (!validation.ok()) return Result<SharedArtifactAllocation>::Error(std::move(validation));

        auto budget_status = enforce_budget_locked(*state, request);
        if (!budget_status.ok())
            return Result<SharedArtifactAllocation>::Error(std::move(budget_status));

        const auto sequence = state->next_id++;
        const auto shared_name = "Local\\OpenOcean_" + std::to_string(state->generation) + "_" +
                                 std::to_string(now_millis()) + "_" +
#ifdef _WIN32
                                 std::to_string(GetCurrentProcessId()) + "_" +
#else
                                 std::to_string(::getpid()) + "_" +
#endif
                                 std::to_string(state->instance_id) + "_" +
                                 std::to_string(sequence);
        const auto reserved = shared_artifact_reserved_bytes(request.bytes);
        if (reserved.is_error()) return Result<SharedArtifactAllocation>::Error(reserved.status());
        auto reservation = std::make_shared<BudgetReservation>(state->ledger, reserved.value());
        if (!reservation->reserved) {
            return Result<SharedArtifactAllocation>::Error(shared_error(
                ErrorCode::kResourceExhausted, "engine shared artifact budget exceeded", "bytes",
                "Release completed artifacts or reduce the requested size."));
        }
        auto handle =
            create_mapping_handle(shared_name, request.bytes + kSharedArtifactHeaderBytes);
        if (handle.is_error()) return Result<SharedArtifactAllocation>::Error(handle.status());

        handle.value()->reservation = std::move(reservation);
        auto initialized = map_handle(handle.value(), request.bytes, MappingAccess::kWrite,
                                      state->generation, true);
        if (initialized.is_error())
            return Result<SharedArtifactAllocation>::Error(initialized.status());
        const auto lease_id = std::to_string(state->generation) + ":" +
                              std::to_string(state->instance_id) + ":" + std::to_string(sequence) +
                              ":" + safe_token(request.run_id);
        SharedArtifactAllocation allocation;
        allocation.descriptor =
            descriptor_for_request(request, shared_name, state->generation, sequence);
        allocation.lease_id = lease_id;
        allocation.shared_name = shared_name;
        allocation.bytes = request.bytes;
        allocation.expires_at = std::chrono::steady_clock::now() + request.lease_ttl;

        AllocationRecord record;
        record.allocation = allocation;
        record.handle = handle.value();
        record.bytes = request.bytes;
        record.reserved_bytes = reserved.value();
        record.run_id = request.run_id;
        record.node_id = request.node_id;
        state->total_bytes += request.bytes;
        state->reserved_bytes += reserved.value();
        state->peak_reserved_bytes = std::max(state->peak_reserved_bytes, state->reserved_bytes);
        state->peak_bytes = std::max(state->peak_bytes, state->total_bytes);
        state->lease_by_name.emplace(shared_name, lease_id);
        state->by_lease.emplace(lease_id, std::move(record));
        return Result<SharedArtifactAllocation>::Ok(std::move(allocation));
    }
}

Result<SharedArtifactMapping> SharedArtifactStore::map_for_write(std::string_view lease_id) {
    auto state = state_from(state_);
    if (state == nullptr) {
        return Result<SharedArtifactMapping>::Error(
            shared_error(ErrorCode::kRuntimeError, "shared artifact store is shut down", "store",
                         "Create a new SharedArtifactStore for the run."));
    }
    cleanup_expired();
    std::lock_guard<std::mutex> lock(state->mutex);
    const auto it = state->by_lease.find(std::string(lease_id));
    if (it == state->by_lease.end()) {
        return Result<SharedArtifactMapping>::Error(
            shared_error(ErrorCode::kFileNotFound, "shared artifact lease is unknown", "lease_id",
                         "Use the lease_id returned by SharedArtifactStore::allocate."));
    }
    if (it->second.allocation.expires_at <= std::chrono::steady_clock::now()) {
        return Result<SharedArtifactMapping>::Error(
            shared_error(ErrorCode::kInvalidArgument, "shared artifact lease expired", "lease_id",
                         "Allocate a new artifact before writing."));
    }
    if (it->second.committed) {
        return Result<SharedArtifactMapping>::Error(
            shared_error(ErrorCode::kInvalidArgument, "shared artifact lease is already committed",
                         "lease_id", "Map committed artifacts for read instead of write."));
    }
    return map_handle(it->second.handle, it->second.bytes, MappingAccess::kWrite,
                      state->generation);
}

Result<SharedArtifactMapping> SharedArtifactStore::map_for_read(
    const ArtifactDescriptor& descriptor) {
    if (!is_shared_memory_descriptor(descriptor)) {
        return Result<SharedArtifactMapping>::Error(
            shared_error(ErrorCode::kInvalidArgument, "artifact descriptor is not shared_memory",
                         "transport.kind", "Use a shared_memory artifact descriptor."));
    }
    auto state = state_from(state_);
    if (state == nullptr) {
        return Result<SharedArtifactMapping>::Error(
            shared_error(ErrorCode::kRuntimeError, "shared artifact store is shut down", "store",
                         "Keep the store alive while reading shared artifacts."));
    }
    cleanup_expired();
    const auto name_it = descriptor.transport.attributes.find("name");
    if (name_it == descriptor.transport.attributes.end()) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kFieldMissing, "shared artifact descriptor is missing name",
            "transport.attributes.name", "Use descriptors returned by SharedArtifactStore."));
    }
    std::unique_lock<std::mutex> lock(state->mutex);
    const auto lease_it = state->lease_by_name.find(name_it->second);
    if (lease_it == state->lease_by_name.end()) {
        return Result<SharedArtifactMapping>::Error(
            shared_error(ErrorCode::kFileNotFound, "shared artifact name is unknown to this store",
                         "transport.attributes.name",
                         "Read the artifact before its lease is released or materialize it."));
    }
    const auto record_it = state->by_lease.find(lease_it->second);
    if (record_it == state->by_lease.end() || !record_it->second.committed) {
        return Result<SharedArtifactMapping>::Error(
            shared_error(ErrorCode::kMissingDependency, "shared artifact is not committed",
                         "transport.attributes.name",
                         "Commit the artifact before exposing it to downstream nodes."));
    }
    const auto record = record_it->second;
    const auto lease = lease_it->second;
    const auto generation = state->generation;
    if (record.allocation.expires_at <= std::chrono::steady_clock::now()) {
        return Result<SharedArtifactMapping>::Error(
            shared_error(ErrorCode::kInvalidArgument, "shared artifact lease expired", "lease_id",
                         "Materialize results before their lease expires."));
    }
    if (descriptor != record.allocation.descriptor) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kInvalidArgument,
            "shared artifact descriptor does not match committed identity", "descriptor",
            "Use the exact committed descriptor, including generation, size and digest."));
    }
    lock.unlock();
    std::lock_guard operation(*record.operation_mutex);
    auto mapping = map_handle(record.handle, record.bytes, MappingAccess::kRead, generation);
    if (mapping.is_error()) return mapping;
    hashing::HashBuilder hash;
    hash.update(mapping.value().data(), mapping.value().size());
    if (hash.finalize().to_hex() != record.content_hash) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kInvalidArgument, "shared artifact content changed after commit", "digest",
            "Release the corrupted artifact and rerun its producer."));
    }
    lock.lock();
    const auto current = state->by_lease.find(lease);
    if (state->closed || state->generation != generation || current == state->by_lease.end() ||
        current->second.handle != record.handle || !current->second.committed ||
        current->second.allocation.expires_at <= std::chrono::steady_clock::now() ||
        current->second.allocation.descriptor != descriptor)
        return Result<SharedArtifactMapping>::Error(
            ErrorCode::kInvalidArgument, "artifact lease changed during read verification");
    return mapping;
}

Status SharedArtifactStore::commit(const SharedArtifactCommitRequest& request) {
    if (request.lease_id.empty() || contains_nul(request.lease_id)) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact commit lease_id is invalid", "lease_id",
                            "Use the lease_id returned by allocation.");
    }
    if (request.digest.empty() || contains_nul(request.digest)) {
        return shared_error(ErrorCode::kInvalidArgument, "shared artifact commit digest is invalid",
                            "digest", "Provide a stable digest after writing bytes.");
    }
    auto state = state_from(state_);
    if (state == nullptr) {
        return shared_error(ErrorCode::kRuntimeError, "shared artifact store is shut down", "store",
                            "Create a new SharedArtifactStore for the run.");
    }
    std::unique_lock<std::mutex> lock(state->mutex);
    const auto it = state->by_lease.find(request.lease_id);
    if (it == state->by_lease.end()) {
        return shared_error(ErrorCode::kFileNotFound, "shared artifact lease is unknown",
                            "lease_id", "Use a live lease_id.");
    }
    if (it->second.allocation.expires_at <= std::chrono::steady_clock::now()) {
        return shared_error(ErrorCode::kInvalidArgument, "shared artifact lease expired",
                            "lease_id", "Allocate and write a new artifact before committing.");
    }
    if (it->second.committed) {
        return shared_error(ErrorCode::kInvalidArgument, "shared artifact already committed",
                            "lease_id", "Committed artifact identity is immutable.");
    }
    if (request.bytes_written != it->second.bytes) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact commit size does not match allocation",
                            "bytes_written", "Commit exactly the allocated byte count for v1.");
    }
    const auto record = it->second;
    const auto generation = state->generation;
    lock.unlock();
    std::lock_guard operation(*record.operation_mutex);
    auto mapping = map_handle(record.handle, record.bytes, MappingAccess::kRead, generation);
    if (mapping.is_error()) return mapping.status();
    hashing::HashBuilder hash;
    hash.update(mapping.value().data(), mapping.value().size());
    const auto actual_hash = hash.finalize().to_hex();
    constexpr std::string_view kVerifiedDigestPrefix = "openocean-hash256:";
    if (request.digest.starts_with(kVerifiedDigestPrefix) &&
        request.digest.substr(kVerifiedDigestPrefix.size()) != actual_hash) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact digest does not match mapped bytes", "digest",
                            "Recompute openocean-hash256 after writing the complete artifact.");
    }
    lock.lock();
    const auto current = state->by_lease.find(request.lease_id);
    if (state->closed || state->generation != generation || current == state->by_lease.end() ||
        current->second.handle != record.handle || current->second.committed ||
        current->second.allocation.expires_at <= std::chrono::steady_clock::now())
        return Status::Error(ErrorCode::kInvalidArgument,
                             "artifact lease changed during commit verification");
    // Retain opaque legacy producer labels, but always capture the bytes' actual
    // identity so later reads detect corruption even with an unverified label.
    current->second.content_hash = actual_hash;
    current->second.allocation.descriptor.transport.attributes["verified_content_digest"] =
        std::string(kVerifiedDigestPrefix) + actual_hash;
    current->second.allocation.descriptor.transport.attributes["producer_digest_verified"] =
        request.digest.starts_with(kVerifiedDigestPrefix) ? "true" : "false";
    current->second.committed = true;
    current->second.allocation.descriptor.artifact.digest = request.digest;
    return Status::Ok();
}

Result<ArtifactDescriptor> SharedArtifactStore::descriptor_for_lease(
    std::string_view lease_id) const {
    auto state = state_from(state_);
    if (state == nullptr) {
        return Result<ArtifactDescriptor>::Error(
            shared_error(ErrorCode::kRuntimeError, "shared artifact store is shut down", "store",
                         "Keep the store alive while reading committed descriptors."));
    }
    std::lock_guard<std::mutex> lock(state->mutex);
    const auto it = state->by_lease.find(std::string(lease_id));
    if (it == state->by_lease.end()) {
        return Result<ArtifactDescriptor>::Error(shared_error(ErrorCode::kFileNotFound,
                                                              "shared artifact lease is unknown",
                                                              "lease_id", "Use a live lease_id."));
    }
    if (it->second.allocation.expires_at <= std::chrono::steady_clock::now()) {
        return Result<ArtifactDescriptor>::Error(
            shared_error(ErrorCode::kInvalidArgument, "shared artifact lease expired", "lease_id",
                         "Materialize results before their lease expires."));
    }
    if (!it->second.committed) {
        return Result<ArtifactDescriptor>::Error(
            shared_error(ErrorCode::kMissingDependency, "shared artifact is not committed",
                         "lease_id", "Commit the artifact before publishing its descriptor."));
    }
    return Result<ArtifactDescriptor>::Ok(it->second.allocation.descriptor);
}

Status SharedArtifactStore::release(std::string_view lease_id) {
    auto state = state_from(state_);
    if (state == nullptr) return Status::Ok();
    decltype(state->by_lease)::node_type allocation;
    {
        std::lock_guard lock(state->mutex);
        const auto it = state->by_lease.find(std::string(lease_id));
        if (it == state->by_lease.end()) return Status::Ok();
        state->lease_by_name.erase(it->second.allocation.shared_name);
        state->total_bytes -= std::min(state->total_bytes, it->second.bytes);
        state->reserved_bytes -= std::min(state->reserved_bytes, it->second.reserved_bytes);
        allocation = state->by_lease.extract(it);
    }
    std::lock_guard operation(*allocation.mapped().operation_mutex);
    secure_zero_mapping(allocation.mapped().handle, allocation.mapped().bytes);
    allocation.mapped().handle->unlink();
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
    stats.reserved_bytes = state->reserved_bytes;
    stats.peak_reserved_bytes = state->peak_reserved_bytes;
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
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->closed = true;
    }
    // Extract existing hash nodes rather than allocating a second lease list.
    // Node ownership and its mapping reservation survive until destruction below,
    // after the store mutex is released. External mappings retain their own handle.
    for (;;) {
        decltype(state->by_lease)::node_type allocation;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->by_lease.empty()) break;
            const auto entry = state->by_lease.begin();
            state->lease_by_name.erase(entry->second.allocation.shared_name);
            state->total_bytes -= std::min(state->total_bytes, entry->second.bytes);
            state->reserved_bytes -= std::min(state->reserved_bytes, entry->second.reserved_bytes);
            allocation = state->by_lease.extract(entry);
        }
        std::lock_guard operation(*allocation.mapped().operation_mutex);
        secure_zero_mapping(allocation.mapped().handle, allocation.mapped().bytes);
        allocation.mapped().handle->unlink();
    }
}

Status validate_shared_artifact_allocation_request(const SharedArtifactAllocationRequest& request,
                                                   const SharedArtifactBudget&,
                                                   const SharedArtifactStats&) {
    if (!valid_identity(request.run_id)) {
        return shared_error(ErrorCode::kInvalidArgument, "shared artifact run_id is invalid",
                            "run_id",
                            "Use a non-empty run id with alnum, dot, dash, or underscore.");
    }
    // Node identities include frame paths. They are opaque accounting keys, never
    // filesystem or OS mapping names; shared_name is independently generated.
    const bool valid_node = !request.node_id.empty() && request.node_id.size() <= 65536U &&
                            std::all_of(request.node_id.begin(), request.node_id.end(),
                                        [](unsigned char ch) { return ch >= 32U && ch != 127U; });
    if (!valid_node) {
        return shared_error(
            ErrorCode::kInvalidArgument, "shared artifact node_id is invalid", "node_id",
            "Use a non-empty frame node identity without control bytes, at most 64 KiB.");
    }
    if (!valid_identity(request.artifact_id)) {
        return shared_error(ErrorCode::kInvalidArgument, "shared artifact artifact_id is invalid",
                            "artifact_id",
                            "Use a stable artifact id with alnum, dot, dash, or underscore.");
    }
    if (request.schema_id.empty() || contains_nul(request.schema_id) ||
        request.schema_version.empty() || contains_nul(request.schema_version) ||
        request.media_type.empty() || contains_nul(request.media_type)) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact schema metadata is invalid", "schema",
                            "Provide schema_id, schema_version, and media_type without NUL bytes.");
    }
    if (request.bytes > std::numeric_limits<std::size_t>::max() - kSharedArtifactHeaderBytes) {
        return shared_error(ErrorCode::kResourceExhausted,
                            "shared artifact layout size overflows the platform limit", "bytes",
                            "Split the artifact into bounded chunks.");
    }
    if (request.bytes == 0U) {
        return shared_error(ErrorCode::kInvalidArgument, "shared artifact bytes must be positive",
                            "bytes", "Request at least one byte.");
    }
    const auto maximum_ttl = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::time_point::max() - std::chrono::steady_clock::now());
    if (request.lease_ttl <= std::chrono::milliseconds::zero() || request.lease_ttl > maximum_ttl) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact lease_ttl is outside the representable positive range",
                            "lease_ttl", "Use a positive lease TTL.");
    }
    if (contains_nul(request.dtype) || contains_nul(request.layout)) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact layout metadata contains NUL", "layout",
                            "Remove embedded NUL bytes from dtype/layout.");
    }
    if (std::any_of(request.shape.begin(), request.shape.end(),
                    [](auto dim) { return dim == 0U; })) {
        return shared_error(ErrorCode::kInvalidArgument,
                            "shared artifact shape dimensions must be positive", "shape",
                            "Use positive dimensions or omit shape for opaque bytes.");
    }
    return Status::Ok();
}

bool is_shared_memory_descriptor(const ArtifactDescriptor& descriptor) noexcept {
    return descriptor.transport.kind == ArtifactTransportKind::kSharedMemory;
}

Status validate_shared_artifact_layout(const ArtifactDescriptor& descriptor) {
    const auto& attrs = descriptor.transport.attributes;
    const auto equals = [&](const char* key, std::string_view expected) {
        const auto value = attrs.find(key);
        return value != attrs.end() && value->second == expected;
    };
    const auto name = attrs.find("name");
    const auto generation = name == attrs.end() ? 0 : generation_from_name(name->second);
    const auto bytes = descriptor.artifact.size_bytes;
    if (!is_shared_memory_descriptor(descriptor) || generation == 0 || bytes == 0 ||
        bytes > std::numeric_limits<std::size_t>::max() - kSharedArtifactHeaderBytes ||
        !equals("layout_version", kSharedArtifactLayoutVersion) ||
        !equals("offset", std::to_string(kSharedArtifactHeaderBytes)) ||
        !equals("bytes", std::to_string(bytes)) ||
        !equals("mapping_bytes", std::to_string(bytes + kSharedArtifactHeaderBytes)) ||
        !equals("generation", std::to_string(generation))) {
        return shared_error(
            ErrorCode::kPluginVersionMismatch,
            "shared artifact descriptor has incompatible layout metadata", "shared_layout",
            "Use the exact openocean.shared.v2 descriptor returned by the allocator.");
    }
    return Status::Ok();
}

Result<SharedArtifactMapping> map_named_shared_artifact_for_write(std::string_view shared_name,
                                                                  std::size_t bytes) {
    constexpr std::string_view kExpectedPrefix = "Local\\OpenOcean_";
    if (!shared_name.starts_with(kExpectedPrefix) ||
        !valid_identity(shared_name.substr(kExpectedPrefix.size())) || shared_name.size() > 240U ||
        bytes == 0U) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kInvalidArgument, "external shared artifact mapping identity is invalid",
            "shared_name",
            "Use the bounded shared_name and byte count returned by the Framework allocator."));
    }
#ifdef _WIN32
    const auto raw_handle =
        OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, std::string(shared_name).c_str());
    if (raw_handle == nullptr) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kIoError, "failed to open Framework shared artifact mapping", "shared_name",
            "Keep the allocation lease alive until the worker commits it."));
    }
    auto handle = std::make_shared<SharedHandle>(raw_handle);
    return map_handle(handle, bytes, MappingAccess::kWrite, generation_from_name(shared_name));
#else
    const auto posix_name =
        "/" + std::string(shared_name.substr(std::string_view("Local\\").size()));
    const int fd = ::shm_open(posix_name.c_str(), O_RDWR | O_CLOEXEC, 0);
    if (fd < 0) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kIoError,
            "failed to open Framework shared artifact: " + std::string(std::strerror(errno)),
            "shared_name", "Keep the producer lease alive until consumers finish."));
    }
    auto handle = std::make_shared<SharedHandle>(fd);
    return map_handle(handle, bytes, MappingAccess::kWrite, generation_from_name(shared_name));
#endif
}

Result<SharedArtifactMapping> map_named_shared_artifact_for_read(std::string_view shared_name,
                                                                 std::size_t bytes) {
    constexpr std::string_view kExpectedPrefix = "Local\\OpenOcean_";
    if (!shared_name.starts_with(kExpectedPrefix) ||
        !valid_identity(shared_name.substr(kExpectedPrefix.size())) || shared_name.size() > 240U ||
        bytes == 0U) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kInvalidArgument, "external shared artifact mapping identity is invalid",
            "shared_name", "Use the descriptor returned by the Framework shared artifact store."));
    }
#ifdef _WIN32
    const auto raw_handle =
        OpenFileMappingA(FILE_MAP_READ, FALSE, std::string(shared_name).c_str());
    if (raw_handle == nullptr) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kIoError, "failed to open Framework shared artifact mapping for read",
            "shared_name",
            "Keep the producer artifact lease alive until downstream consumers finish."));
    }
    auto handle = std::make_shared<SharedHandle>(raw_handle);
    return map_handle(handle, bytes, MappingAccess::kRead, generation_from_name(shared_name));
#else
    const auto posix_name =
        "/" + std::string(shared_name.substr(std::string_view("Local\\").size()));
    const int fd = ::shm_open(posix_name.c_str(), O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return Result<SharedArtifactMapping>::Error(shared_error(
            ErrorCode::kIoError,
            "failed to open Framework shared artifact: " + std::string(std::strerror(errno)),
            "shared_name", "Keep the producer lease alive until consumers finish."));
    }
    auto handle = std::make_shared<SharedHandle>(fd);
    return map_handle(handle, bytes, MappingAccess::kRead, generation_from_name(shared_name));
#endif
}

std::map<std::string, std::string> shared_artifact_snapshot_attributes(
    const ArtifactDescriptor& descriptor, std::string_view prefix) {
    auto attrs = artifact_snapshot_attributes(descriptor, prefix);
    auto transport_prefix = std::string(prefix);
    transport_prefix += ".transport.";
    auto attribute_prefix = std::string(prefix);
    attribute_prefix += ".attribute.";
    for (const auto& [key, value] : descriptor.transport.attributes) {
        attrs[transport_prefix + key] = value;
    }
    for (const auto& [key, value] : descriptor.attributes) {
        attrs[attribute_prefix + key] = value;
    }
    return attrs;
}

}  // namespace openocean::artifact
