#include "sdk_files.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/hashing/sha256.hpp"
#include "openocean/io/path_encoding.hpp"
#include "openocean/io/read_text_file.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "sdk_diagnostics.hpp"
#include "sdk_package_spec.hpp"

namespace openocean::plugin {
using OrderedJson = nlohmann::ordered_json;
namespace sdk_detail {}
using namespace sdk_detail;

namespace sdk_detail {
[[nodiscard]] bool contains_nul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}
[[nodiscard]] bool path_has_parent_ref(const std::filesystem::path& path) {
    return std::any_of(path.begin(), path.end(), [](const auto& part) { return part == ".."; });
}
[[nodiscard]] std::string rel_string(const std::filesystem::path& path) {
    return io::path_to_utf8(path);
}
[[nodiscard]] bool unsafe_relative_path(const std::filesystem::path& path) {
    const auto text = rel_string(path);
    return text.empty() || text.size() > 240U || contains_nul(text) || path.is_absolute() ||
           path_has_parent_ref(path);
}
[[nodiscard]] bool path_is_within(const std::filesystem::path& candidate,
                                  const std::filesystem::path& root) {
    std::error_code ec;
    const auto normalized_root = std::filesystem::weakly_canonical(root, ec);
    if (ec) return false;
    const auto normalized_candidate = std::filesystem::weakly_canonical(candidate, ec);
    if (ec) return false;
    auto candidate_it = normalized_candidate.begin();
    for (auto root_it = normalized_root.begin(); root_it != normalized_root.end();
         ++root_it, ++candidate_it) {
        if (candidate_it == normalized_candidate.end() || *candidate_it != *root_it) {
            return false;
        }
    }
    return normalized_candidate != normalized_root;
}
[[nodiscard]] bool path_is_under_logs(const std::filesystem::path& path) {
    auto it = path.begin();
    if (it == path.end()) return false;
    return rel_string(*it) == "logs";
}
[[nodiscard]] std::string digest_text(std::string_view content) {
    hashing::HashBuilder builder;
    builder.update("openocean.sdk.file.v1");
    builder.update(content);
    return "xxh256:" + builder.finalize().to_hex();
}
[[nodiscard]] std::string digest_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) return {};
    hashing::HashBuilder builder;
    builder.update("openocean.sdk.file.v1");
    constexpr std::size_t limit = 2ULL * 1024ULL * 1024ULL * 1024ULL;
    std::size_t consumed = 0;
    std::array<char, 64U * 1024U> chunk{};
    while (file) {
        const auto request = std::min(chunk.size(), limit - consumed + 1);
        file.read(chunk.data(), static_cast<std::streamsize>(request));
        const auto count = static_cast<std::size_t>(file.gcount());
        if (count > limit - consumed || file.bad()) return {};
        consumed += count;
        builder.update(std::string_view(chunk.data(), count));
    }
    if (!file.eof()) return {};
    return "xxh256:" + builder.finalize().to_hex();
}
[[nodiscard]] std::string read_binary_file_content(const std::filesystem::path& path) {
    auto content = io::read_text_file_bounded(path, 2ULL * 1024ULL * 1024ULL * 1024ULL);
    if (!content.ok()) throw std::invalid_argument(content.status().message());
    return std::move(content).value();
}
[[nodiscard]] std::string package_digest(const std::map<std::string, std::string>& file_digests) {
    hashing::HashBuilder builder;
    builder.update("openocean.sdk.apkg.v1");
    for (const auto& [path, digest] : file_digests) {
        builder.update(path);
        builder.update("\n");
        builder.update(digest);
        builder.update("\n");
    }
    return "xxh256:" + builder.finalize().to_hex();
}
[[nodiscard]] Status write_text_file(const std::filesystem::path& path, std::string_view content) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
        return sdk_status(ErrorCode::kIoError, "failed to create SDK output directory",
                          io::path_to_utf8(path.parent_path()),
                          "Choose a writable package directory.");
    }
    resource::AtomicFileWriter writer(path);
    auto status = writer.open();
    if (status.ok()) status = writer.write(content.data(), content.size());
    if (status.ok()) status = writer.commit();
    if (!status.ok()) {
        auto message = std::string("failed to write SDK output file: ") + status.message();
        if (writer.committed()) {
            message += "; publication succeeded but directory durability failed";
        }
        const auto rollback = writer.rollback_checked();
        if (!rollback.ok()) message += "; temporary-file cleanup failed: " + rollback.message();
        return sdk_status(status.code(), std::move(message), io::path_to_utf8(path),
                          "Inspect the reported write/publication phase before retrying.");
    }

    return Status::Ok();
}
[[nodiscard]] Status write_generated_file(const std::filesystem::path& root,
                                          const GeneratedFile& file) {
    const auto path = root / file.relative_path;
    auto status = write_text_file(path, file.content);
    if (!status.ok()) return status;
#ifndef _WIN32
    if (file.kind == GeneratedFileKind::kRuntimeBinary) {
        std::error_code ec;
        std::filesystem::permissions(path,
                                     std::filesystem::perms::owner_exec |
                                         std::filesystem::perms::group_exec |
                                         std::filesystem::perms::others_exec,
                                     std::filesystem::perm_options::add, ec);
        if (ec)
            return sdk_status(ErrorCode::kIoError,
                              "failed to set packaged runtime executable permissions",
                              rel_string(file.relative_path),
                              "Use a filesystem supporting executable plugin files.");
    }
#endif
    return Status::Ok();
}
[[nodiscard]] Result<std::string> read_text_file(const std::filesystem::path& path,
                                                 std::string field_path, std::size_t max_bytes) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        return Result<std::string>::Error(
            sdk_status(ErrorCode::kFileNotFound, "SDK package file is missing",
                       std::move(field_path), "Rebuild the .apkg directory package."));
    }
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        return Result<std::string>::Error(
            sdk_status(ErrorCode::kInvalidArgument, "SDK package path is not a regular file",
                       std::move(field_path), "Use regular files inside the .apkg package."));
    }
    auto content = io::read_text_file_bounded(path, max_bytes);
    if (!content.ok())
        return Result<std::string>::Error(sdk_status(
            content.status().code(), content.status().message(), std::move(field_path),
            "Keep metadata within 16 MiB and declared runtime/archive content within its budget."));
    return content;
}
}  // namespace sdk_detail

Result<PackageRuntimeFile> lock_package_runtime_file(const std::filesystem::path& source,
                                                     std::string relative_path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(source, ec);
    if (!runtime_path_key(relative_path) || contains_nul(io::path_to_utf8(source)) || ec ||
        size > 2ULL * 1024ULL * 1024ULL * 1024ULL) {
        return Result<PackageRuntimeFile>::Error(sdk_status(
            ErrorCode::kInvalidArgument, "Runtime file is missing or exceeds the 2 GiB limit",
            "execution.runtime_files", "Regenerate the explicit runtime dependency lock."));
    }
    std::ifstream input(source, std::ios::binary);
    std::string content(static_cast<std::size_t>(size), '\0');
    if (!input.read(content.data(), static_cast<std::streamsize>(size)) ||
        input.peek() != std::char_traits<char>::eof())
        return Result<PackageRuntimeFile>::Error(sdk_status(
            ErrorCode::kIoError, "Cannot read stable runtime file", "execution.runtime_files",
            "Regenerate the explicit runtime dependency lock."));
    const auto digest = digest_text(content);
    return Result<PackageRuntimeFile>::Ok(
        PackageRuntimeFile{source, std::move(relative_path), digest});
}

Result<std::vector<GeneratedFile>> read_package_runtime_files(
    const PackageExecutionSpec& execution) {
    std::vector<GeneratedFile> files;
    std::uint64_t total = 0;
    std::set<std::string> paths;
    if (execution.runtime_files.size() > 256U)
        return Result<std::vector<GeneratedFile>>::Error(
            sdk_status(ErrorCode::kInvalidArgument, "Runtime closure exceeds 256 files",
                       "execution.runtime_files", "Reduce the explicit closure."));
    for (const auto& file : execution.runtime_files) {
        const auto key = runtime_path_key(file.relative_path);
        const bool valid_hash = (file.digest.starts_with("xxh256:") && valid_digest(file.digest)) ||
                                (file.digest.starts_with("sha256:") &&
                                 valid_digest(std::string_view(file.digest).substr(7)));
        if (!key || !paths.insert(*key).second || !valid_hash) {
            return Result<std::vector<GeneratedFile>>::Error(sdk_status(
                ErrorCode::kInvalidArgument, "Invalid explicit runtime file path or digest",
                "execution.runtime_files", "Regenerate the explicit runtime dependency lock."));
        }
        std::error_code ec;
        const auto size = std::filesystem::file_size(file.source_path, ec);
        constexpr auto limit = 2ULL * 1024ULL * 1024ULL * 1024ULL;
        if (contains_nul(io::path_to_utf8(file.source_path)) || ec || size > limit - total)
            return Result<std::vector<GeneratedFile>>::Error(sdk_status(
                ErrorCode::kInvalidArgument, "Runtime closure is missing a file or exceeds 2 GiB",
                "execution.runtime_files", "Regenerate the explicit runtime dependency lock."));
        total += size;
        std::ifstream input(file.source_path, std::ios::binary);
        std::string content(static_cast<std::size_t>(size), '\0');
        if (!input.read(content.data(), static_cast<std::streamsize>(size)) ||
            input.peek() != std::char_traits<char>::eof() ||
            (file.digest.starts_with("sha256:") ? hashing::sha256(content)
                                                : digest_text(content)) != file.digest) {
            return Result<std::vector<GeneratedFile>>::Error(sdk_status(
                ErrorCode::kInvalidArgument, "Runtime file digest mismatch: " + file.relative_path,
                "execution.runtime_files", "Regenerate the explicit runtime dependency lock."));
        }
        files.push_back(GeneratedFile{GeneratedFileKind::kRuntimeBinary,
                                      io::path_from_utf8(file.relative_path), std::move(content)});
    }
    return Result<std::vector<GeneratedFile>>::Ok(std::move(files));
}

}  // namespace openocean::plugin
