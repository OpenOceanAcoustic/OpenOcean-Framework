#include "openocean/trace/trace_recorder.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <fstream>
#include <limits>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>

#include "openocean/resource/atomic_file_writer.hpp"

#include "trace_codec.hpp"
#include "trace_storage.hpp"
namespace openocean::trace {
namespace detail {
Result<std::string> read_trace_bytes(std::istream& input, std::uint64_t max_bytes) {
        std::string bytes;
        std::array<char, 64U * 1024U> block{};
        while (input) {
            input.read(block.data(), static_cast<std::streamsize>(block.size()));
            const auto count = static_cast<std::size_t>(input.gcount());
            if (count > max_bytes - bytes.size()) {
                return Result<std::string>::Error(ErrorCode::kResourceExhausted,
                                                   "Trace artifact grew beyond file limit while reading");
            }
            bytes.append(block.data(), count);
        }
        if (!input.eof()) return Result<std::string>::Error(
            ErrorCode::kIoError, "Unable to read complete trace artifact");
        return Result<std::string>::Ok(std::move(bytes));
}
Status persist_trace(const std::filesystem::path& path, std::string_view bytes) {
    resource::AtomicFileWriter writer(path);
    auto status = writer.open();
    if (!status.ok()) return status;
    status = writer.write(bytes.data(), bytes.size());
    if (!status.ok()) return status;
    return writer.commit();
}
}
Result<TraceArtifact> read_trace_artifact(const std::filesystem::path& path,
                                          TraceReadLimits limits) noexcept {
    try {
        std::error_code ec;
        const auto file_size = std::filesystem::file_size(path, ec);
        if (ec) {
            return Result<TraceArtifact>::Error(ErrorCode::kFileNotFound,
                                                "Unable to read trace artifact");
        }
        if (file_size > limits.max_file_bytes) {
            return Result<TraceArtifact>::Error(ErrorCode::kResourceExhausted,
                                                "Trace artifact exceeds file limit");
        }
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            return Result<TraceArtifact>::Error(ErrorCode::kIoError,
                                                "Unable to open trace artifact");
        }
        auto bytes = detail::read_trace_bytes(input, limits.max_file_bytes);
        if (!bytes.ok()) return Result<TraceArtifact>::Error(bytes.status());
        return detail::decode_trace(bytes.value(), path, limits);
    } catch (const std::exception&) {
        return Result<TraceArtifact>::Error(ErrorCode::kIoError, "Unable to decode trace artifact");
    }
}

}
