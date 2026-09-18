#include "openocean/identity/semantic_value.hpp"

#include <stdexcept>

#include "openocean/hashing/semantic_encoding.hpp"

namespace openocean::identity {
Result<hashing::Digest> fingerprint_value(std::string_view domain,
                                          const nlohmann::json& value) try {
    if (domain.empty()) throw std::invalid_argument("semantic identity domain is empty");
    hashing::HashBuilder builder;
    const auto text = [&](std::string_view text_value) {
        builder.update_canonical_u64(text_value.size());
        builder.update(text_value);
    };
    text("openocean.semantic_value.v1");
    text(domain);
    auto status = hashing::append_semantic_value(builder, value);
    if (!status.ok()) return Result<hashing::Digest>::Error(std::move(status));
    return Result<hashing::Digest>::Ok(builder.finalize());
} catch (const std::exception& error) {
    return Result<hashing::Digest>::Error(
        Status::Error(ErrorCode::kInvalidArgument, error.what(), "identity.semantic_value"));
}
}  // namespace openocean::identity
