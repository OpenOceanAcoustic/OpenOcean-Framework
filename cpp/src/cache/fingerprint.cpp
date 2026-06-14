/// @file fingerprint.cpp
/// @brief FingerprintBuilder 的实现。

#include "openocean/cache/fingerprint.hpp"

namespace openocean {
namespace cache {

void FingerprintBuilder::feed_input_param(const std::string& key, const std::string& value) {
    builder_.update(key);
    builder_.update(value);
}

void FingerprintBuilder::feed_input_param(const std::string& key, double value) {
    builder_.update(key);
    builder_.update(value);
}

void FingerprintBuilder::feed_input_param(const std::string& key, std::int64_t value) {
    builder_.update(key);
    builder_.update(static_cast<std::uint64_t>(value));
}

void FingerprintBuilder::feed_plugin_version(const std::string& plugin_name,
                                              const std::string& version) {
    builder_.update(plugin_name);
    builder_.update(version);
}

void FingerprintBuilder::feed_schema_version(const std::string& schema_name, int version) {
    builder_.update(schema_name);
    builder_.update(static_cast<std::uint64_t>(version));
}

void FingerprintBuilder::feed_upstream_digest(const hashing::Digest& upstream) {
    builder_.update(upstream.bytes.data(), upstream.bytes.size());
}

Fingerprint FingerprintBuilder::finalize() {
    return Fingerprint{builder_.finalize()};
}

}  // namespace cache
}  // namespace openocean
