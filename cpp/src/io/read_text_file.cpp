#include "openocean/io/read_text_file.hpp"

#include <algorithm>
#include <fstream>

namespace openocean::io {
Result<std::string> read_text_file_bounded(const std::filesystem::path& path,
                                           std::size_t max_bytes) try {
    if (max_bytes == 0)
        return Result<std::string>::Error(ErrorCode::kInvalidArgument,
                                          "file byte budget must be positive");
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        std::error_code error;
        if (!std::filesystem::exists(path, error) && !error)
            return Result<std::string>::Error(ErrorCode::kFileNotFound,
                                              "bounded text file does not exist");
        return Result<std::string>::Error(ErrorCode::kIoError, "unable to open bounded text file");
    }
    std::string result;
    char block[8192];
    while (result.size() < max_bytes) {
        const auto requested = std::min(sizeof(block), max_bytes - result.size());
        input.read(block, static_cast<std::streamsize>(requested));
        const auto received = static_cast<std::size_t>(input.gcount());
        result.append(block, received);
        if (input.bad())
            return Result<std::string>::Error(ErrorCode::kIoError, "bounded text file read failed");
        if (input.eof()) return Result<std::string>::Ok(std::move(result));
        if (input.fail())
            return Result<std::string>::Error(ErrorCode::kIoError, "bounded text file read failed");
    }
    char probe = 0;
    input.get(probe);
    if (input)
        return Result<std::string>::Error(ErrorCode::kResourceExhausted,
                                          "text file exceeds its byte budget");
    if (input.bad() || !input.eof())
        return Result<std::string>::Error(ErrorCode::kIoError, "bounded text file probe failed");
    return Result<std::string>::Ok(std::move(result));
} catch (const std::exception& error) {
    return Result<std::string>::Error(ErrorCode::kIoError, error.what());
}
}  // namespace openocean::io
