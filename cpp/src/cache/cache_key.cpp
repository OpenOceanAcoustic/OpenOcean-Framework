#include "openocean/cache/cache_key.hpp"
#include <sstream>

namespace openocean::cache {
std::string CacheKey::to_string() const {
    std::ostringstream oss;
    oss << node_name << "@" << plugin_version << ":"
        << fingerprint.short_hex();
    return oss.str();
}

}  // namespace openocean::cache
