#include "openocean/resource/atomic_file_writer.hpp"

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <random>
#include <stdexcept>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace openocean::resource {
namespace {
std::atomic<std::uint64_t> cleanup_failures{0};

[[nodiscard]] std::filesystem::path make_temp_path(const std::filesystem::path& target) {
    std::random_device source;
    std::mt19937 generator(source());
    std::uniform_int_distribution<> distribution(0, 15);
    constexpr char hex[] = "0123456789abcdef";
    std::string suffix = ".tmp.";
    for (int index = 0; index < 16; ++index) {
        suffix.push_back(hex[distribution(generator)]);
    }
    auto path = target;
    path += std::filesystem::path(suffix);
    return path;
}

// Publication and directory durability are distinct: after rename succeeds,
// failure to fsync the parent cannot truthfully be reported as an unchanged target.
[[nodiscard]] Status atomic_replace(const std::filesystem::path& from,
                                    const std::filesystem::path& to, bool& published) {
#ifdef _WIN32
    published = MoveFileExW(from.c_str(), to.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    return published ? Status::Ok()
                     : Status::Error(ErrorCode::kIoError, "atomic file replace failed");
#else
    const auto parent = to.has_parent_path() ? to.parent_path() : std::filesystem::path(".");
    if (::rename(from.c_str(), to.c_str()) != 0)
        return Status::Error(ErrorCode::kIoError, "atomic file replace failed");
    published = true;
    const int directory = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY);
    if (directory < 0)
        return Status::Error(ErrorCode::kIoError,
                             "file published but parent directory open failed");
    const bool synced = ::fsync(directory) == 0;
    const bool closed = ::close(directory) == 0;
    if (!synced || !closed)
        return Status::Error(ErrorCode::kIoError,
                             "file published but parent directory durability failed");
    return Status::Ok();
#endif
}

[[nodiscard]] Status remove_file(const std::filesystem::path& path) {
    std::error_code error;
    const auto parent = path.has_parent_path() ? path.parent_path() : std::filesystem::path(".");
    const auto parent_status = std::filesystem::status(parent, error);
    if (!error && std::filesystem::exists(parent_status) &&
        !std::filesystem::is_directory(parent_status))
        return Status::Error(ErrorCode::kIoError,
                             "atomic temporary file parent is no longer a directory");
    error.clear();
    std::filesystem::remove(path, error);
    if (error)
        return Status::Error(ErrorCode::kIoError,
                             "atomic temporary file cleanup failed: " + error.message());
    return Status::Ok();
}

}  // namespace

AtomicFileWriter::~AtomicFileWriter() noexcept { rollback(); }

AtomicFileWriter::AtomicFileWriter(AtomicFileWriter&& other) noexcept
    : target_path_(std::move(other.target_path_)),
      temp_path_(std::move(other.temp_path_)),
      file_(other.file_),
      committed_(other.committed_) {
    other.file_ = nullptr;
    other.temp_path_.clear();
    other.committed_ = false;
}

AtomicFileWriter& AtomicFileWriter::operator=(AtomicFileWriter&& other) noexcept {
    if (this == &other) return *this;
    // The source receives our previous resources before cleanup. On failure it
    // retains their ownership and can retry; neither object loses a resource.
    target_path_.swap(other.target_path_);
    temp_path_.swap(other.temp_path_);
    std::swap(file_, other.file_);
    std::swap(committed_, other.committed_);
    other.rollback();
    return *this;
}

Status AtomicFileWriter::open() {
    if (file_ != nullptr || committed_ || !temp_path_.empty()) {
        return Status::Error(ErrorCode::kInternal,
                             "AtomicFileWriter is already open, committed, or awaiting rollback");
    }
    for (int attempt = 0; attempt < 16 && file_ == nullptr; ++attempt) {
        temp_path_ = make_temp_path(target_path_);
#ifdef _WIN32
        if (_wfopen_s(&file_, temp_path_.c_str(), L"wbx") != 0) file_ = nullptr;
#else
        file_ = std::fopen(temp_path_.c_str(), "wbx");
#endif
    }
    if (file_ == nullptr) {
        temp_path_.clear();  // No file was acquired; never remove a collided filename.
        return Status::Error(ErrorCode::kIoError,
                             "unable to create a unique atomic temporary file");
    }
    return Status::Ok();
}

Status AtomicFileWriter::write(const void* data, std::size_t size_bytes) {
    if (file_ == nullptr) {
        return Status::Error(ErrorCode::kInternal, "AtomicFileWriter is not open");
    }
    if (size_bytes == 0U) return Status::Ok();
    if (data == nullptr)
        return Status::Error(ErrorCode::kInvalidArgument, "nonempty atomic write requires data");
    const auto written = std::fwrite(data, 1U, size_bytes, file_);
    if (written != size_bytes) {
        return Status::Error(ErrorCode::kIoError,
                             "atomic file write was incomplete: " + std::to_string(written) + "/" +
                                 std::to_string(size_bytes));
    }
    return Status::Ok();
}

Status AtomicFileWriter::commit() {
    if (file_ == nullptr) {
        return Status::Error(ErrorCode::kInternal, "AtomicFileWriter is not open");
    }
    if (std::fflush(file_) != 0) {
        return Status::Error(ErrorCode::kIoError, "atomic file fflush failed");
    }
#ifdef _WIN32
    if (_commit(_fileno(file_)) != 0) {
        return Status::Error(ErrorCode::kIoError, "atomic file _commit failed");
    }
#else
    if (::fsync(fileno(file_)) != 0) {
        return Status::Error(ErrorCode::kIoError, "atomic file fsync failed");
    }
#endif
    const bool closed = std::fclose(file_) == 0;
    file_ = nullptr;
    if (!closed) return Status::Error(ErrorCode::kIoError, "atomic file close failed");
    auto status = atomic_replace(temp_path_, target_path_, committed_);
    if (committed_) temp_path_.clear();
    return status;
}

Status AtomicFileWriter::rollback_checked() {
    bool closed = true;
    if (file_ != nullptr) {
        closed = std::fclose(file_) == 0;
        file_ = nullptr;
    }
    if (!committed_ && !temp_path_.empty()) {
        auto status = remove_file(temp_path_);
        if (!status.ok()) return status;  // Retain path for retry; never lose cleanup ownership.
        temp_path_.clear();
    }
    if (!closed)
        return Status::Error(ErrorCode::kIoError, "atomic file close during rollback failed");
    return Status::Ok();
}

void AtomicFileWriter::rollback() noexcept {
    try {
        if (auto status = rollback_checked(); !status.ok()) ++cleanup_failures;
    } catch (...) {
        ++cleanup_failures;
    }
}

std::uint64_t AtomicFileWriter::cleanup_failure_count() noexcept {
    return cleanup_failures.load(std::memory_order_relaxed);
}

}  // namespace openocean::resource
