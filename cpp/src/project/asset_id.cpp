#include "openocean/project/asset_id.hpp"

#include <array>
#include <cctype>
#include <iomanip>
#include <random>
#include <sstream>

namespace openocean::project {

namespace {

[[nodiscard]] bool is_lower_hex(char value) noexcept {
    return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
}

[[nodiscard]] Status asset_id_error(std::string message) {
    return Status::Error(ErrorCode::kInvalidArgument,
                         std::move(message),
                         "project.asset_id",
                         {}, {}, "asset_id",
                         "Use a lowercase RFC 4122 UUID v4 value.");
}

}  // namespace

Result<AssetId> AssetId::parse(std::string_view value) {
    if (value.size() != 36) {
        return Result<AssetId>::Error(asset_id_error("AssetId must contain 36 characters"));
    }
    for (std::size_t index = 0; index < value.size(); ++index) {
        const bool separator = index == 8 || index == 13 || index == 18 || index == 23;
        if (separator ? value[index] != '-' : !is_lower_hex(value[index])) {
            return Result<AssetId>::Error(asset_id_error("AssetId is not canonical lowercase UUID text"));
        }
    }
    if (value[14] != '4' || (value[19] != '8' && value[19] != '9' &&
                             value[19] != 'a' && value[19] != 'b')) {
        return Result<AssetId>::Error(asset_id_error("AssetId must be an RFC 4122 UUID v4"));
    }
    return Result<AssetId>::Ok(AssetId(std::string(value)));
}

Result<AssetId> AssetId::generate(const AssetIdStringGenerator& generator) {
    if (generator) {
        auto generated = generator();
        if (generated.is_error()) return Result<AssetId>::Error(generated.status());
        return parse(generated.value());
    }

    std::array<unsigned char, 16> bytes{};
    std::random_device source;
    for (auto& byte : bytes) byte = static_cast<unsigned char>(source() & 0xffU);
    bytes[6] = static_cast<unsigned char>((bytes[6] & 0x0fU) | 0x40U);
    bytes[8] = static_cast<unsigned char>((bytes[8] & 0x3fU) | 0x80U);

    std::ostringstream text;
    text << std::hex << std::nouppercase << std::setfill('0');
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        if (index == 4 || index == 6 || index == 8 || index == 10) text << '-';
        text << std::setw(2) << static_cast<unsigned int>(bytes[index]);
    }
    return parse(text.str());
}

}  // namespace openocean::project
