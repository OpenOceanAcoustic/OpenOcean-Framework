/// @file scoped_temp_dir.cpp
#include "openocean/resource/scoped_temp_dir.hpp"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <random>
#include <stdexcept>

#include "openocean/io/path_encoding.hpp"

namespace openocean::resource {
namespace {
std::atomic<std::uint64_t> cleanup_failures{0};
std::filesystem::path make_temp_name(const std::string& prefix, const std::filesystem::path& root) {
    std::random_device source;
    std::mt19937 generator(source());
    std::uniform_int_distribution<> distribution(0, 15);
    constexpr char hex[] = "0123456789abcdef";
    std::string suffix(16, '0');
    std::generate(suffix.begin(), suffix.end(), [&] { return hex[distribution(generator)]; });
    return root / io::path_from_utf8(prefix + suffix);
}
}  // namespace

ScopedTempDir::ScopedTempDir(const std::string& prefix, const std::filesystem::path& root) {
    if (prefix.find_first_of("/\\") != std::string::npos || prefix.find('\0') != std::string::npos)
        throw std::invalid_argument(
            "Temporary directory prefix must be a single filename component");
    const auto parent = root.empty() ? std::filesystem::temp_directory_path() : root;
    std::filesystem::create_directories(parent);
    for (int attempt = 0; attempt < 16; ++attempt) {
        const auto candidate = make_temp_name(prefix, parent);
        // Allocate the retained path before acquiring filesystem ownership.
        path_ = io::path_to_utf8(candidate);
        std::error_code error;
        if (!std::filesystem::create_directory(candidate, error)) {
            if (!error) continue;  // Name collision; never acquire an existing directory.
            throw std::filesystem::filesystem_error("Cannot create temporary directory", candidate,
                                                    error);
        }
        owns_ = true;
#ifndef _WIN32
        std::filesystem::permissions(candidate, std::filesystem::perms::owner_all,
                                     std::filesystem::perm_options::replace, error);
        if (error) {
            const auto creation_error = error;
            if (auto status = cleanup(); !status.ok()) ++cleanup_failures;
            throw std::filesystem::filesystem_error(
                "Cannot restrict temporary directory permissions", candidate, creation_error);
        }
#endif
        return;
    }
    throw std::runtime_error("Unable to allocate a unique temporary directory");
}

ScopedTempDir::~ScopedTempDir() {
    try {
        if (auto status = cleanup(); !status.ok()) ++cleanup_failures;
    } catch (...) {
        ++cleanup_failures;  // Destructor cannot propagate; exposed for engine drain diagnostics.
    }
}

ScopedTempDir::ScopedTempDir(ScopedTempDir&& other) noexcept
    : path_(std::move(other.path_)), owns_(other.owns_) {
    other.path_.clear();
    other.owns_ = false;
}

ScopedTempDir& ScopedTempDir::operator=(ScopedTempDir&& other) noexcept {
    if (this == &other) return *this;
    path_.swap(other.path_);
    std::swap(owns_, other.owns_);
    try {
        if (auto status = other.cleanup(); status.ok())
            other.path_.clear();
        else
            ++cleanup_failures;  // Source retains failed cleanup ownership for retry.
    } catch (...) {
        ++cleanup_failures;
    }
    return *this;
}

Status ScopedTempDir::cleanup() {
    if (!owns_ || path_.empty()) return Status::Ok();
    std::error_code error;
    // remove_all removes symlinks themselves; it never follows a directory link
    // into an unrelated tree as the old stat-based traversal did.
    const auto owned_path = io::path_from_utf8(path_);
    const auto parent_status = std::filesystem::status(owned_path.parent_path(), error);
    if (!error && std::filesystem::exists(parent_status) &&
        !std::filesystem::is_directory(parent_status))
        return Status::Error(ErrorCode::kIoError,
                             "Temporary directory parent is no longer a directory");
    error.clear();
    std::filesystem::remove_all(owned_path, error);
    if (error)
        return Status::Error(ErrorCode::kIoError,
                             "Temporary directory cleanup failed: " + error.message());
    owns_ = false;
    return Status::Ok();
}

std::uint64_t ScopedTempDir::cleanup_failure_count() noexcept {
    return cleanup_failures.load(std::memory_order_relaxed);
}

std::string ScopedTempDir::release() {
    auto released = path_;  // Copy can fail; retain ownership in that case.
    owns_ = false;
    return released;
}
}  // namespace openocean::resource
