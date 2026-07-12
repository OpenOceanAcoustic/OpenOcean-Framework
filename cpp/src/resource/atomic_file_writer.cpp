#include "openocean/resource/atomic_file_writer.hpp"

#include <cstdio>
#include <filesystem>
#include <random>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace openocean::resource {
namespace {

[[nodiscard]] std::filesystem::path make_temp_path(
    const std::filesystem::path& target) {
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

[[nodiscard]] bool atomic_replace(const std::filesystem::path& from,
                                  const std::filesystem::path& to) noexcept {
#ifdef _WIN32
    return MoveFileExW(from.c_str(), to.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    if (::rename(from.c_str(), to.c_str()) != 0) return false;
    const int directory = ::open(to.parent_path().c_str(), O_RDONLY | O_DIRECTORY);
    if (directory < 0) return false;
    const bool synced = ::fsync(directory) == 0;
    ::close(directory);
    return synced;
#endif
}

void remove_file(const std::filesystem::path& path) noexcept {
#ifdef _WIN32
    (void)DeleteFileW(path.c_str());
#else
    (void)::unlink(path.c_str());
#endif
}

}  // namespace

AtomicFileWriter::~AtomicFileWriter() noexcept { rollback(); }

AtomicFileWriter::AtomicFileWriter(AtomicFileWriter&& other) noexcept
    : target_path_(std::move(other.target_path_)),
      temp_path_(std::move(other.temp_path_)),
      file_(other.file_),
      committed_(other.committed_) {
    other.file_ = nullptr;
    other.committed_ = false;
}

AtomicFileWriter& AtomicFileWriter::operator=(AtomicFileWriter&& other) noexcept {
    if (this == &other) return *this;
    rollback();
    target_path_ = std::move(other.target_path_);
    temp_path_ = std::move(other.temp_path_);
    file_ = other.file_;
    committed_ = other.committed_;
    other.file_ = nullptr;
    other.committed_ = false;
    return *this;
}

Status AtomicFileWriter::open() {
    if (file_ != nullptr) {
        return Status::Error(ErrorCode::kInternal, "AtomicFileWriter is already open");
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
        return Status::Error(ErrorCode::kIoError,
                             "unable to create a unique atomic temporary file");
    }
    return Status::Ok();
}

Status AtomicFileWriter::write(const void* data, std::size_t size_bytes) noexcept {
    if (file_ == nullptr) {
        return Status::Error(ErrorCode::kInternal, "AtomicFileWriter is not open");
    }
    if (data == nullptr || size_bytes == 0U) return Status::Ok();
    const auto written = std::fwrite(data, 1U, size_bytes, file_);
    if (written != size_bytes) {
        return Status::Error(ErrorCode::kIoError,
                             "atomic file write was incomplete: " +
                                 std::to_string(written) + "/" +
                                 std::to_string(size_bytes));
    }
    return Status::Ok();
}

Status AtomicFileWriter::commit() noexcept {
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
    std::fclose(file_);
    file_ = nullptr;
    if (!atomic_replace(temp_path_, target_path_)) {
        committed_ = false;
        remove_file(temp_path_);
        return Status::Error(ErrorCode::kIoError, "atomic file replace failed");
    }
    committed_ = true;
    return Status::Ok();
}

void AtomicFileWriter::rollback() noexcept {
    if (file_ != nullptr) {
        std::fclose(file_);
        file_ = nullptr;
    }
    if (!committed_ && !temp_path_.empty()) remove_file(temp_path_);
}

}  // namespace openocean::resource
