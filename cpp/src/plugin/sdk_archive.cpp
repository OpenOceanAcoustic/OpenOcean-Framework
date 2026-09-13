#include "openocean/plugin/sdk.hpp"


#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>

#include "openocean/io/path_encoding.hpp"

#include "sdk_diagnostics.hpp"
#include "sdk_files.hpp"
#include "sdk_archive.hpp"
#include <archive.h>
#include <archive_entry.h>

namespace openocean::plugin {
using OrderedJson = nlohmann::ordered_json;
namespace sdk_detail {}
using namespace sdk_detail;

inline constexpr std::uint64_t kMaxApkgArchiveBytes = 512ULL * 1024ULL * 1024U;
inline constexpr std::size_t kMaxApkgArchiveEntries = 4096U;

namespace sdk_detail {
[[nodiscard]] Status archive_status(std::string message, archive* handle,
                                    std::string field = "archive_path") {
    const char* detail = handle == nullptr ? nullptr : archive_error_string(handle);
    if (detail != nullptr && *detail != '\0') message += ": " + std::string(detail);
    return sdk_status(ErrorCode::kIoError, std::move(message), std::move(field),
                      "Rebuild the APKG archive and verify filesystem permissions.");
}
[[nodiscard]] std::filesystem::path archive_staging_path(const std::filesystem::path&) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() / ("openocean_apkg_" + std::to_string(stamp));
}
}  // namespace sdk_detail

Result<ApkgPackage> pack_apkg_archive(const std::filesystem::path& package_root,
                                      const std::filesystem::path& archive_path) {
    if (archive_path.empty() || archive_path.extension() != ".apkg") {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument, "compressed APKG path must use the .apkg extension",
            "archive_path", "Choose a fresh file path ending in .apkg."));
    }
    auto inspected = inspect_apkg_package(package_root);
    if (inspected.is_error()) return inspected;
    std::error_code ec;
    if (std::filesystem::exists(archive_path, ec)) {
        return Result<ApkgPackage>::Error(
            sdk_status(ErrorCode::kInvalidArgument, "compressed APKG output already exists",
                       "archive_path", "Choose a fresh output file."));
    }
    std::filesystem::create_directories(archive_path.parent_path(), ec);
    if (ec) {
        return Result<ApkgPackage>::Error(
            sdk_status(ErrorCode::kIoError, "failed to create APKG output directory",
                       "archive_path", "Choose a writable output directory."));
    }

    archive* writer = archive_write_new();
    if (writer == nullptr) {
        return Result<ApkgPackage>::Error(
            archive_status("failed to allocate APKG archive writer", nullptr));
    }
    archive_write_set_format_zip(writer);
    archive_write_set_options(writer, "zip:compression=deflate");
#ifdef _WIN32
    const auto archive_open_result = archive_write_open_filename_w(writer, archive_path.c_str());
#else
    const auto archive_open_result = archive_write_open_filename(writer, archive_path.c_str());
#endif
    if (archive_open_result != ARCHIVE_OK) {
        auto status = archive_status("failed to open compressed APKG output", writer);
        archive_write_free(writer);
        return Result<ApkgPackage>::Error(std::move(status));
    }

    auto package = std::move(inspected).value();
    for (const auto& file : package.files) {
        if (unsafe_relative_path(file.relative_path)) {
            archive_write_close(writer);
            archive_write_free(writer);
            std::filesystem::remove(archive_path, ec);
            return Result<ApkgPackage>::Error(
                sdk_status(ErrorCode::kInvalidArgument, "APKG contains an unsafe archive path",
                           rel_string(file.relative_path), "Only package safe relative files."));
        }
        archive_entry* entry = archive_entry_new();
        const auto relative = rel_string(file.relative_path);
        archive_entry_set_pathname_utf8(entry, relative.c_str());
        archive_entry_set_filetype(entry, AE_IFREG);
        archive_entry_set_perm(entry, file.kind == GeneratedFileKind::kRuntimeBinary ? 0755 : 0644);
        archive_entry_set_size(entry, static_cast<la_int64_t>(file.content.size()));
        const bool header_ok = archive_write_header(writer, entry) == ARCHIVE_OK;
        const auto written =
            header_ok && !file.content.empty()
                ? archive_write_data(writer, file.content.data(), file.content.size())
                : static_cast<la_ssize_t>(file.content.size());
        archive_entry_free(entry);
        if (!header_ok || written != static_cast<la_ssize_t>(file.content.size())) {
            auto status = archive_status("failed to write compressed APKG entry", writer, relative);
            archive_write_close(writer);
            archive_write_free(writer);
            std::filesystem::remove(archive_path, ec);
            return Result<ApkgPackage>::Error(std::move(status));
        }
    }
    if (archive_write_close(writer) != ARCHIVE_OK) {
        auto status = archive_status("failed to finalize compressed APKG", writer);
        archive_write_free(writer);
        std::filesystem::remove(archive_path, ec);
        return Result<ApkgPackage>::Error(std::move(status));
    }
    archive_write_free(writer);
    package.package_root = archive_path;
    return Result<ApkgPackage>::Ok(std::move(package));
}

namespace sdk_detail {
[[nodiscard]] Result<std::filesystem::path> extract_apkg_archive(
    const std::filesystem::path& archive_path) {
    const auto staging = archive_staging_path(archive_path);
    std::error_code ec;
    std::filesystem::create_directories(staging, ec);
    if (ec) {
        return Result<std::filesystem::path>::Error(
            sdk_status(ErrorCode::kIoError, "failed to create APKG extraction staging directory",
                       "archive_path", "Verify temporary directory permissions."));
    }
    archive* reader = archive_read_new();
    archive_read_support_format_zip(reader);
    archive_read_support_filter_all(reader);
#ifdef _WIN32
    const auto archive_open_result =
        archive_read_open_filename_w(reader, archive_path.c_str(), 10240);
#else
    const auto archive_open_result =
        archive_read_open_filename(reader, archive_path.c_str(), 10240);
#endif
    if (archive_open_result != ARCHIVE_OK) {
        auto status = archive_status("failed to open compressed APKG", reader);
        archive_read_free(reader);
        std::filesystem::remove_all(staging, ec);
        return Result<std::filesystem::path>::Error(std::move(status));
    }

    std::set<std::string> paths;
    std::uint64_t total_bytes = 0;
    std::size_t entries = 0;
    archive_entry* entry = nullptr;
    while (archive_read_next_header(reader, &entry) == ARCHIVE_OK) {
        const char* raw = archive_entry_pathname_utf8(entry);
        const std::filesystem::path relative =
            raw == nullptr ? std::filesystem::path{} : io::path_from_utf8(raw);
        const auto key = rel_string(relative.lexically_normal());
        const auto type = archive_entry_filetype(entry);
        const auto declared_size = archive_entry_size(entry);
        if (raw == nullptr || key.empty() || unsafe_relative_path(relative) || type != AE_IFREG ||
            archive_entry_symlink(entry) != nullptr || archive_entry_hardlink(entry) != nullptr ||
            !paths.insert(key).second || ++entries > kMaxApkgArchiveEntries || declared_size < 0 ||
            total_bytes + static_cast<std::uint64_t>(declared_size) > kMaxApkgArchiveBytes) {
            archive_read_close(reader);
            archive_read_free(reader);
            std::filesystem::remove_all(staging, ec);
            return Result<std::filesystem::path>::Error(
                sdk_status(ErrorCode::kInvalidArgument,
                           "compressed APKG contains an unsafe or unsupported entry",
                           key.empty() ? "archive.entry" : key,
                           "Use unique regular relative files within APKG limits."));
        }
        total_bytes += static_cast<std::uint64_t>(declared_size);
        const auto output = staging / relative.lexically_normal();
        std::filesystem::create_directories(output.parent_path(), ec);
        if (ec) break;
        std::ofstream stream(output, std::ios::binary | std::ios::trunc);
        if (!stream.is_open()) {
            ec = std::make_error_code(std::errc::io_error);
            break;
        }
        std::array<char, 16384> buffer{};
        la_ssize_t count = 0;
        while ((count = archive_read_data(reader, buffer.data(), buffer.size())) > 0) {
            stream.write(buffer.data(), count);
            if (!stream.good()) {
                ec = std::make_error_code(std::errc::io_error);
                break;
            }
        }
        if (count < 0 || ec) break;
    }
    archive_read_close(reader);
    archive_read_free(reader);
    if (ec || entries == 0) {
        std::filesystem::remove_all(staging, ec);
        return Result<std::filesystem::path>::Error(
            sdk_status(ErrorCode::kIoError, "failed to extract compressed APKG", "archive_path",
                       "Rebuild the archive and verify temporary storage."));
    }
    return Result<std::filesystem::path>::Ok(staging);
}
}  // namespace sdk_detail

}  // namespace openocean::plugin
