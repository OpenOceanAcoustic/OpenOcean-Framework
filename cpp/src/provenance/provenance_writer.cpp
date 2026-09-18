#include "openocean/provenance/provenance_writer.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <string>
#include <system_error>
#include <utility>

#include "openocean/io/json.hpp"
#include "openocean/resource/atomic_file_writer.hpp"

namespace openocean {
namespace provenance {

namespace {

Status validate_output_path(const std::filesystem::path& path) {
    if (path.empty()) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "RunSnapshot output path must not be empty");
    }
    if (path.filename().empty()) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "RunSnapshot output path must include a file name");
    }

    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        const bool exists = std::filesystem::exists(parent, ec);
        if (ec) {
            return Status::Error(ErrorCode::kIoError,
                                 "Unable to inspect RunSnapshot parent path: " + ec.message());
        }
        if (!exists) {
            return Status::Error(ErrorCode::kFileNotFound,
                                 "RunSnapshot parent path does not exist: " + parent.string());
        }
        const bool is_dir = std::filesystem::is_directory(parent, ec);
        if (ec) {
            return Status::Error(ErrorCode::kIoError,
                                 "Unable to inspect RunSnapshot parent directory: " + ec.message());
        }
        if (!is_dir) {
            return Status::Error(ErrorCode::kInvalidArgument,
                                 "RunSnapshot parent path is not a directory: " + parent.string());
        }
    }

    return Status::Ok();
}

Status validate_input_path(const std::filesystem::path& path) {
    if (path.empty()) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "RunSnapshot input path must not be empty");
    }

    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec);
    if (ec) {
        return Status::Error(ErrorCode::kIoError,
                             "Unable to inspect RunSnapshot input path: " + ec.message());
    }
    if (!exists) {
        return Status::Error(ErrorCode::kFileNotFound,
                             "RunSnapshot file does not exist: " + path.string());
    }
    if (!std::filesystem::is_regular_file(path, ec)) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "RunSnapshot input path is not a regular file: " + path.string());
    }
    if (ec) {
        return Status::Error(ErrorCode::kIoError,
                             "Unable to inspect RunSnapshot input file: " + ec.message());
    }
    return Status::Ok();
}

Result<RunSnapshot> read_error(ErrorCode code, std::string message) {
    return Result<RunSnapshot>::Error(Status::Error(code, std::move(message)));
}

}  // namespace

Status validate_run_snapshot_for_write(const RunSnapshot& snapshot) noexcept {
    if (snapshot.metadata.schema_version != kRunSnapshotSchemaVersion) {
        return Status::Error(ErrorCode::kSchemaViolation,
                             "Unsupported RunSnapshot schema version: " +
                                 std::to_string(snapshot.metadata.schema_version));
    }
    if (snapshot.metadata.run_id.empty()) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "RunSnapshot metadata.run_id must not be empty");
    }
    if (snapshot.metadata.started_unix_millis != 0 && snapshot.metadata.finished_unix_millis != 0 &&
        snapshot.metadata.finished_unix_millis < snapshot.metadata.started_unix_millis) {
        return Status::Error(
            ErrorCode::kInvalidArgument,
            "RunSnapshot finished_unix_millis is earlier than started_unix_millis");
    }
    if (std::any_of(snapshot.nodes.begin(), snapshot.nodes.end(),
                    [](const auto& node) { return node.node_id.empty() && node.task_id == 0; })) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "RunSnapshot node record must include node_id or task_id");
    }
    return Status::Ok();
}

Status ProvenanceWriter::write_json(const RunSnapshot& snapshot,
                                    const std::filesystem::path& path) noexcept {
    try {
        auto status = validate_run_snapshot_for_write(snapshot);
        if (status.is_error()) return status;

        status = validate_output_path(path);
        if (status.is_error()) return status;

        nlohmann::json json = snapshot;
        const auto payload = json.dump(2);

        resource::AtomicFileWriter writer(path.string());
        status = writer.open();
        if (status.is_error()) return status;
        status = writer.write(payload.data(), payload.size());
        if (status.is_error()) return status;
        return writer.commit();
    } catch (const std::exception& ex) {
        return Status::Error(ErrorCode::kInternal,
                             std::string("Failed to write RunSnapshot: ") + ex.what());
    } catch (...) {
        return Status::Error(ErrorCode::kInternal,
                             "Failed to write RunSnapshot: unknown exception");
    }
}

Result<RunSnapshot> ProvenanceWriter::read_json(const std::filesystem::path& path) const noexcept {
    try {
        auto status = validate_input_path(path);
        if (status.is_error()) return Result<RunSnapshot>::Error(status);

        std::ifstream file(path, std::ios::binary);
        if (!file) {
            return read_error(ErrorCode::kIoError,
                              "Unable to open RunSnapshot file: " + path.string());
        }
        constexpr std::size_t limit = 128U * 1024U * 1024U;
        std::string payload;
        std::array<char, 65536> block{};
        while (file) {
            file.read(block.data(), static_cast<std::streamsize>(block.size()));
            const auto count = static_cast<std::size_t>(file.gcount());
            if (count > limit - payload.size())
                return read_error(ErrorCode::kResourceExhausted, "Snapshot exceeds 128 MiB");
            payload.append(block.data(), count);
        }
        if (!file.eof()) return read_error(ErrorCode::kIoError, "Snapshot read failed");
        auto parsed = io::parse_json(payload, {.max_bytes = 128U * 1024U * 1024U});
        if (!parsed.ok()) {
            return read_error(ErrorCode::kJsonSyntax,
                              "Failed to read RunSnapshot JSON: " + parsed.status().message());
        }
        auto json = std::move(parsed).value();
        if (!json.is_object()) {
            return read_error(ErrorCode::kParseError,
                              "RunSnapshot file is not valid JSON object: " + path.string());
        }

        const auto schema_version = json.value("schema_version", 0U);
        if (schema_version == 0U || schema_version > kRunSnapshotSchemaVersion) {
            return read_error(
                ErrorCode::kSchemaViolation,
                "Unsupported RunSnapshot schema version: " + std::to_string(schema_version));
        }

        RunSnapshot snapshot;
        from_json(json, snapshot);
        if (schema_version < kRunSnapshotSchemaVersion) {
            snapshot.metadata.schema_version = kRunSnapshotSchemaVersion;
        }
        status = validate_run_snapshot_for_write(snapshot);
        if (status.is_error()) return Result<RunSnapshot>::Error(status);
        return Result<RunSnapshot>::Ok(std::move(snapshot));
    } catch (const std::exception& ex) {
        return read_error(ErrorCode::kInternal,
                          std::string("Failed to read RunSnapshot: ") + ex.what());
    } catch (...) {
        return read_error(ErrorCode::kInternal, "Failed to read RunSnapshot: unknown exception");
    }
}

}  // namespace provenance
}  // namespace openocean
