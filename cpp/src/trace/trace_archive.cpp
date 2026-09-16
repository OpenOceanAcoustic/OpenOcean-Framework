#include "openocean/trace/trace_archive.hpp"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <map>
#include <mutex>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif
#include "trace_codec.hpp"
#include "trace_storage.hpp"
namespace openocean::trace {
namespace {
struct FileIdentity {
    std::uintmax_t size{};
    std::filesystem::file_time_type write_time{};
    std::uint64_t device{};
    std::uint64_t object{};
    bool operator==(const FileIdentity&) const noexcept = default;
};

Result<FileIdentity> publication_identity(const std::filesystem::path& path) {
    std::error_code error;
    const auto status = std::filesystem::status(path, error);
    if (error || !std::filesystem::is_regular_file(status))
        return Result<FileIdentity>::Error(ErrorCode::kFileNotFound, "Trace file is unavailable");
    const auto size = std::filesystem::file_size(path, error);
    if (error)
        return Result<FileIdentity>::Error(ErrorCode::kIoError,
                                           "Unable to inspect trace file size");
    const auto write_time = std::filesystem::last_write_time(path, error);
    if (error)
        return Result<FileIdentity>::Error(ErrorCode::kIoError,
                                           "Unable to inspect trace publication time");
#ifdef _WIN32
    const auto handle = ::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return Result<FileIdentity>::Error(ErrorCode::kIoError,
                                           "Unable to inspect trace publication identity");
    BY_HANDLE_FILE_INFORMATION file{};
    const auto file_ok = ::GetFileInformationByHandle(handle, &file) != 0;
    ::CloseHandle(handle);
    if (!file_ok)
        return Result<FileIdentity>::Error(ErrorCode::kIoError,
                                           "Unable to inspect trace publication identity");
    return Result<FileIdentity>::Ok(FileIdentity{
        size,
        write_time,
        static_cast<std::uint64_t>(file.dwVolumeSerialNumber),
        (static_cast<std::uint64_t>(file.nFileIndexHigh) << 32U) |
            static_cast<std::uint64_t>(file.nFileIndexLow),
    });
#else
    struct stat file {};
    if (::stat(path.c_str(), &file) != 0)
        return Result<FileIdentity>::Error(ErrorCode::kIoError,
                                           "Unable to inspect trace publication identity");
    return Result<FileIdentity>::Ok(FileIdentity{
        size,
        write_time,
        static_cast<std::uint64_t>(file.st_dev),
        static_cast<std::uint64_t>(file.st_ino),
    });
#endif
}
}  // namespace

struct TraceArchive::Impl {
    struct Entry {
        std::string expected_digest;
        FileIdentity identity;
        std::shared_ptr<const TraceArtifact> artifact;
        std::size_t bytes;
        std::uint64_t use;
    };
    explicit Impl(std::size_t limit) : max_bytes(limit) {}
    std::size_t max_bytes;
    mutable std::mutex mutex;
    std::map<std::filesystem::path, Entry> entries;
    std::size_t bytes{};
    std::uint64_t clock{};
};
TraceArchive::TraceArchive(std::size_t max_bytes) : impl_(std::make_unique<Impl>(max_bytes)) {
    if (!max_bytes) throw std::invalid_argument("Trace cache budget must be positive");
}
TraceArchive::~TraceArchive() = default;
Result<TraceEventPage> TraceArchive::query(const std::filesystem::path& path,
                                           std::string_view expected_digest,
                                           const TraceEventQuery& query) const try {
    if (!query.limit || query.limit > 1000)
        return Result<TraceEventPage>::Error(ErrorCode::kInvalidArgument,
                                             "Trace page limit must be 1..1000");
    auto identity = publication_identity(path);
    if (!identity.ok()) return Result<TraceEventPage>::Error(identity.status());
    std::shared_ptr<const TraceArtifact> artifact;
    {
        std::lock_guard lock(impl_->mutex);
        auto it = impl_->entries.find(path);
        if (it != impl_->entries.end() && it->second.expected_digest == expected_digest &&
            it->second.identity == identity.value()) {
            artifact = it->second.artifact;
            it->second.use = ++impl_->clock;
        }
    }
    if (!artifact) {
        std::ifstream input(path, std::ios::binary);
        if (!input)
            return Result<TraceEventPage>::Error(ErrorCode::kIoError, "Unable to open trace file");
        auto bytes = detail::read_trace_bytes(input, TraceReadLimits{}.max_file_bytes);
        if (!bytes.ok()) return Result<TraceEventPage>::Error(bytes.status());
        auto stable_identity = publication_identity(path);
        if (!stable_identity.ok()) return Result<TraceEventPage>::Error(stable_identity.status());
        if (stable_identity.value() != identity.value())
            return Result<TraceEventPage>::Error(ErrorCode::kIoError,
                                                 "Trace publication changed while reading");
        auto decoded = detail::decode_trace(bytes.value(), path, {});
        if (!decoded.ok()) return Result<TraceEventPage>::Error(decoded.status());
        artifact = std::make_shared<TraceArtifact>(std::move(decoded).value());
        if (artifact->summary.payload_digest != expected_digest)
            return Result<TraceEventPage>::Error(ErrorCode::kCacheCorrupt,
                                                 "Trace digest differs from run record");
        std::uint64_t previous = 0;
        std::size_t resident =
            sizeof(TraceArtifact) + artifact->events.capacity() * sizeof(TraceEvent);
        for (const auto& event : artifact->events) {
            if (!event.sequence || event.sequence <= previous)
                return Result<TraceEventPage>::Error(ErrorCode::kCacheCorrupt,
                                                     "Trace sequence index is invalid");
            previous = event.sequence;
            resident += detail::estimated_event_bytes(event) + event.attributes.size() * 128;
        }
        if (resident <= impl_->max_bytes) {
            std::lock_guard lock(impl_->mutex);
            auto old = impl_->entries.find(path);
            if (old != impl_->entries.end()) {
                impl_->bytes -= old->second.bytes;
                impl_->entries.erase(old);
            }
            while (impl_->bytes > impl_->max_bytes - resident && !impl_->entries.empty()) {
                auto oldest = std::min_element(
                    impl_->entries.begin(), impl_->entries.end(),
                    [](const auto& a, const auto& b) { return a.second.use < b.second.use; });
                impl_->bytes -= oldest->second.bytes;
                impl_->entries.erase(oldest);
            }
            impl_->entries.emplace(path, Impl::Entry{std::string(expected_digest), identity.value(),
                                                     artifact, resident, ++impl_->clock});
            impl_->bytes += resident;
        }
    }
    if (artifact->summary.payload_digest != expected_digest)
        return Result<TraceEventPage>::Error(ErrorCode::kCacheCorrupt,
                                             "Trace digest differs from run record");
    TraceEventPage page;
    page.summary = artifact->summary;
    page.next_sequence = query.after_sequence;
    const auto first = std::upper_bound(
        artifact->events.begin(), artifact->events.end(), query.after_sequence,
        [](auto sequence, const TraceEvent& event) { return sequence < event.sequence; });
    for (auto it = first; it != artifact->events.end(); ++it) {
        const auto& event = *it;
        if ((!query.node_id.empty() && query.node_id != event.node_id) ||
            (!query.event_name.empty() && query.event_name != event.name) ||
            (!query.channels.empty() && std::find(query.channels.begin(), query.channels.end(),
                                                  event.channel) == query.channels.end()))
            continue;
        if (page.events.size() == query.limit) {
            page.exhausted = false;
            break;
        }
        page.events.push_back(event);
        page.next_sequence = event.sequence;
    }
    return Result<TraceEventPage>::Ok(std::move(page));
} catch (const std::exception& error) {
    return Result<TraceEventPage>::Error(ErrorCode::kIoError, error.what());
}
}  // namespace openocean::trace
