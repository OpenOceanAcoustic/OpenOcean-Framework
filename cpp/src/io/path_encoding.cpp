#include "openocean/io/path_encoding.hpp"

#include <algorithm>
#include <iterator>

namespace openocean::io {

std::filesystem::path path_from_utf8(std::string_view value) {
    std::u8string encoded;
    encoded.reserve(value.size());
    std::transform(value.begin(), value.end(), std::back_inserter(encoded), [](char byte) {
        return static_cast<char8_t>(static_cast<unsigned char>(byte));
    });
    return std::filesystem::path(encoded);
}

std::string path_to_utf8(const std::filesystem::path& value) {
    const auto encoded = value.generic_u8string();
    std::string result;
    result.reserve(encoded.size());
    std::transform(encoded.begin(), encoded.end(), std::back_inserter(result),
                   [](char8_t byte) { return static_cast<char>(byte); });
    return result;
}

}  // namespace openocean::io
