#include "openocean/io/path_encoding.hpp"

namespace openocean::io {

std::filesystem::path path_from_utf8(std::string_view value) {
    std::u8string encoded;
    encoded.reserve(value.size());
    for (const auto byte : value) {
        encoded.push_back(static_cast<char8_t>(static_cast<unsigned char>(byte)));
    }
    return std::filesystem::path(encoded);
}

std::string path_to_utf8(const std::filesystem::path& value) {
    const auto encoded = value.generic_u8string();
    std::string result;
    result.reserve(encoded.size());
    for (const auto byte : encoded) {
        result.push_back(static_cast<char>(byte));
    }
    return result;
}

}  // namespace openocean::io
