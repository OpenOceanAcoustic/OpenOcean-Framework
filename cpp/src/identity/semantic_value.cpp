#include "openocean/identity/semantic_value.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>

#include "openocean/hashing/hash_builder.hpp"
namespace openocean::identity {
namespace {
void text(hashing::HashBuilder& builder, std::string_view value) {
    builder.update_canonical_u64(value.size());
    builder.update(value);
}
void feed(hashing::HashBuilder& builder, const nlohmann::json& value, std::size_t depth,
          std::size_t& budget) {
    if (depth > 64 || budget == 0)
        throw std::invalid_argument("semantic value exceeds depth/node budget");
    --budget;
    if (value.is_null())
        builder.update_canonical_u64(0);
    else if (value.is_boolean()) {
        builder.update_canonical_u64(1);
        builder.update_canonical_u64(value.get<bool>());
    } else if (value.is_number_unsigned() ||
               (value.is_number_integer() && value.get<std::int64_t>() >= 0)) {
        builder.update_canonical_u64(2);
        builder.update_canonical_u64(value.get<std::uint64_t>());
    } else if (value.is_number_integer()) {
        builder.update_canonical_u64(3);
        builder.update_canonical_u64(static_cast<std::uint64_t>(value.get<std::int64_t>()));
    } else if (value.is_number_float()) {
        const auto number = value.get<double>();
        if (!std::isfinite(number)) throw std::invalid_argument("semantic number must be finite");
        builder.update_canonical_u64(4);
        builder.update_canonical_f64(number);
    } else if (value.is_string()) {
        builder.update_canonical_u64(5);
        text(builder, value.get_ref<const std::string&>());
    } else if (value.is_array()) {
        builder.update_canonical_u64(6);
        builder.update_canonical_u64(value.size());
        for (const auto& child : value) feed(builder, child, depth + 1, budget);
    } else if (value.is_object()) {
        builder.update_canonical_u64(7);
        builder.update_canonical_u64(value.size());
        // nlohmann::json's object map sorts UTF-8 keys; array order remains semantic.
        for (const auto& [key, child] : value.items()) {
            text(builder, key);
            feed(builder, child, depth + 1, budget);
        }
    } else
        throw std::invalid_argument("unsupported semantic JSON value");
}
}  // namespace
Result<hashing::Digest> fingerprint_value(std::string_view domain,
                                          const nlohmann::json& value) try {
    if (domain.empty()) throw std::invalid_argument("semantic identity domain is empty");
    hashing::HashBuilder builder;
    text(builder, "openocean.semantic_value.v1");
    text(builder, domain);
    std::size_t budget = 1024U * 1024U;
    feed(builder, value, 0, budget);
    return Result<hashing::Digest>::Ok(builder.finalize());
} catch (const std::exception& error) {
    return Result<hashing::Digest>::Error(
        Status::Error(ErrorCode::kInvalidArgument, error.what(), "identity.semantic_value"));
}
}  // namespace openocean::identity
