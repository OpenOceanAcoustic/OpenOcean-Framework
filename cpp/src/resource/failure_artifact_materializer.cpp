#include "openocean/resource/failure_artifact_materializer.hpp"

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/resource/resource_manager.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <fstream>
#include <system_error>

namespace openocean::resource {
namespace {

using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;

[[nodiscard]] const char* outcome_text(FailureArtifactOutcome outcome) noexcept {
    switch (outcome) {
        case FailureArtifactOutcome::kCopied: return "copied";
        case FailureArtifactOutcome::kSkipped: return "skipped";
        case FailureArtifactOutcome::kError: return "error";
    }
    return "error";
}

[[nodiscard]] Result<std::string> digest_file(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return Result<std::string>::Error(ErrorCode::kIoError, "cannot open failure artifact");
    }
    hashing::HashBuilder hash;
    std::array<char, 64U * 1024U> buffer{};
    while (stream) {
        stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = stream.gcount();
        if (count > 0) hash.update(buffer.data(), static_cast<std::size_t>(count));
    }
    if (!stream.eof()) {
        return Result<std::string>::Error(ErrorCode::kIoError, "cannot read failure artifact");
    }
    return Result<std::string>::Ok(hash.finalize().to_hex());
}

[[nodiscard]] Status write_manifest(const FailureArtifactReport& report) {
    Json items = Json::array();
    for (const auto& item : report.items) {
        items.push_back(Json{
            {"source_relative_path", item.source_relative_path.generic_string()},
            {"materialized_relative_path", item.materialized_relative_path.generic_string()},
            {"size_bytes", item.size_bytes},
            {"digest", item.digest},
            {"outcome", outcome_text(item.outcome)},
            {"message", item.message},
        });
    }
    const Json manifest{
        {"format", "openocean.failure_artifacts"},
        {"format_version", 1},
        {"copied_files", report.copied_files},
        {"skipped_files", report.skipped_files},
        {"error_files", report.error_files},
        {"copied_bytes", report.copied_bytes},
        {"items", std::move(items)},
    };
    const auto temporary = report.manifest_path.string() + ".tmp";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream) return Status::Error(ErrorCode::kIoError, "cannot create failure artifact manifest");
        stream << manifest.dump(2) << '\n';
        if (!stream.good()) return Status::Error(ErrorCode::kIoError, "cannot write failure artifact manifest");
    }
    std::error_code ec;
    fs::rename(temporary, report.manifest_path, ec);
    if (ec) {
        fs::remove(temporary, ec);
        return Status::Error(ErrorCode::kIoError, "cannot publish failure artifact manifest");
    }
    return Status::Ok();
}

void record_skipped(FailureArtifactReport& report,
                    FailureArtifactItem item,
                    std::string message) {
    item.outcome = FailureArtifactOutcome::kSkipped;
    item.message = std::move(message);
    ++report.skipped_files;
    report.items.push_back(std::move(item));
}

void record_error(FailureArtifactReport& report,
                  FailureArtifactItem item,
                  std::string message) {
    item.outcome = FailureArtifactOutcome::kError;
    item.message = std::move(message);
    ++report.error_files;
    report.items.push_back(std::move(item));
}

[[nodiscard]] bool same_or_descendant(const fs::path& candidate,
                                      const fs::path& root) {
    const auto relative = candidate.lexically_relative(root);
    if (relative.empty()) return false;
    if (relative == ".") return true;
    return *relative.begin() != "..";
}

}  // namespace

FailureArtifactMaterializer::FailureArtifactMaterializer(FailureArtifactLimits limits)
    : limits_(limits) {}

Result<FailureArtifactReport> FailureArtifactMaterializer::materialize(
    const std::vector<fs::path>& source_roots,
    const fs::path& artifact_root) const {
    if (artifact_root.empty() || limits_.max_files == 0 || limits_.max_total_bytes == 0) {
        return Result<FailureArtifactReport>::Error(
            ErrorCode::kInvalidArgument, "failure artifact limits and root must be non-zero");
    }
    std::error_code ec;
    const auto absolute_artifact_root = fs::absolute(artifact_root, ec).lexically_normal();
    if (ec) {
        return Result<FailureArtifactReport>::Error(
            ErrorCode::kInvalidArgument, "failure artifact root cannot be resolved");
    }
    for (const auto& source_root : source_roots) {
        ec.clear();
        const auto absolute_source_root = fs::absolute(source_root, ec).lexically_normal();
        if (ec) continue;
        if (same_or_descendant(absolute_artifact_root, absolute_source_root) ||
            same_or_descendant(absolute_source_root, absolute_artifact_root)) {
            return Result<FailureArtifactReport>::Error(
                ErrorCode::kInvalidArgument,
                "failure artifact source and destination trees cannot overlap");
        }
    }
    ec.clear();
    if (fs::exists(artifact_root, ec)) {
        return Result<FailureArtifactReport>::Error(
            ErrorCode::kInvalidArgument,
            "failure artifact root already exists");
    }
    ec.clear();
    if (fs::is_symlink(fs::symlink_status(artifact_root, ec))) {
        return Result<FailureArtifactReport>::Error(
            ErrorCode::kInvalidArgument, "failure artifact root cannot be a symbolic link");
    }
    ec.clear();
    if (!fs::create_directories(artifact_root, ec) && ec) {
        return Result<FailureArtifactReport>::Error(
            ErrorCode::kIoError, "cannot create failure artifact root");
    }

    FailureArtifactReport report;
    report.artifact_root = artifact_root;
    report.manifest_path = artifact_root / "manifest.json";

    for (std::size_t root_index = 0; root_index < source_roots.size(); ++root_index) {
        const auto& source_root = source_roots[root_index];
        ec.clear();
        const auto root_status = fs::symlink_status(source_root, ec);
        if (ec || !fs::is_directory(root_status) || fs::is_symlink(root_status)) {
            FailureArtifactItem item;
            item.source_relative_path = "root_" + std::to_string(root_index);
            record_error(report, std::move(item), "source root is not a regular directory");
            continue;
        }

        fs::recursive_directory_iterator iterator(
            source_root, fs::directory_options::skip_permission_denied, ec);
        const fs::recursive_directory_iterator end;
        while (!ec && iterator != end) {
            const auto path = iterator->path();
            const auto relative = fs::relative(path, source_root, ec);
            if (ec) break;
            FailureArtifactItem item;
            item.source_relative_path = fs::path("root_" + std::to_string(root_index)) / relative;
            item.materialized_relative_path = item.source_relative_path;

            const auto entry_status = iterator->symlink_status(ec);
            if (ec) break;
            if (fs::is_symlink(entry_status)) {
                record_skipped(report, std::move(item), "symbolic links are not materialized");
                ++iterator;
                continue;
            }
            if (fs::is_directory(entry_status)) {
                ++iterator;
                continue;
            }
            if (!fs::is_regular_file(entry_status)) {
                record_skipped(report, std::move(item), "non-regular files are not materialized");
                ++iterator;
                continue;
            }

            item.size_bytes = iterator->file_size(ec);
            if (ec) break;
            if (report.copied_files >= limits_.max_files) {
                record_skipped(report, std::move(item), "file count budget exceeded");
                ++iterator;
                continue;
            }
            if (item.size_bytes > limits_.max_total_bytes - report.copied_bytes) {
                record_skipped(report, std::move(item), "byte budget exceeded");
                ++iterator;
                continue;
            }

            auto digest = digest_file(path);
            if (digest.is_error()) {
                record_error(report, std::move(item), digest.status().message());
                ++iterator;
                continue;
            }
            const auto destination = artifact_root / item.materialized_relative_path;
            fs::create_directories(destination.parent_path(), ec);
            if (ec) {
                record_error(report, std::move(item), "cannot create artifact directory");
                ec.clear();
                ++iterator;
                continue;
            }
            fs::copy_file(path, destination, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                record_error(report, std::move(item), "cannot copy failure artifact");
                ec.clear();
                ++iterator;
                continue;
            }
            item.digest = std::move(digest).value();
            item.outcome = FailureArtifactOutcome::kCopied;
            ++report.copied_files;
            report.copied_bytes += item.size_bytes;
            report.items.push_back(std::move(item));
            ++iterator;
        }
        if (ec) {
            FailureArtifactItem item;
            item.source_relative_path = "root_" + std::to_string(root_index);
            record_error(report, std::move(item), "cannot enumerate source root");
            ec.clear();
        }
    }

    const auto manifest_status = write_manifest(report);
    if (!manifest_status.ok()) {
        return Result<FailureArtifactReport>::Error(manifest_status);
    }
    return Result<FailureArtifactReport>::Ok(std::move(report));
}

Result<FailureArtifactReport> finalize_failure_resources(
    ResourceManager& manager,
    const fs::path& artifact_root,
    FailureArtifactLimits limits) {
    const auto paths = manager.managed_temp_directories();
    FailureArtifactMaterializer materializer(limits);
    auto result = materializer.materialize(paths, artifact_root);
    manager.force_release_all();
    return result;
}

}  // namespace openocean::resource
