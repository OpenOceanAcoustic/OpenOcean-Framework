#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace openocean {

struct Version {
    std::uint32_t major = 0;
    std::uint32_t minor = 1;
    std::uint32_t patch = 0;

    [[nodiscard]] std::string to_string() const;

    [[nodiscard]] friend bool operator==(const Version& lhs, const Version& rhs) noexcept {
        return lhs.major == rhs.major && lhs.minor == rhs.minor && lhs.patch == rhs.patch;
    }

    [[nodiscard]] friend bool operator!=(const Version& lhs, const Version& rhs) noexcept {
        return !(lhs == rhs);
    }

    [[nodiscard]] friend bool operator<(const Version& lhs, const Version& rhs) noexcept {
        if (lhs.major != rhs.major) return lhs.major < rhs.major;
        if (lhs.minor != rhs.minor) return lhs.minor < rhs.minor;
        return lhs.patch < rhs.patch;
    }

    [[nodiscard]] friend bool operator>(const Version& lhs, const Version& rhs) noexcept {
        return rhs < lhs;
    }

    [[nodiscard]] friend bool operator<=(const Version& lhs, const Version& rhs) noexcept {
        return !(rhs < lhs);
    }

    [[nodiscard]] friend bool operator>=(const Version& lhs, const Version& rhs) noexcept {
        return !(lhs < rhs);
    }
};

struct BuildInfo {
    std::string compiler;
    std::string compiler_version;
    std::string build_type;
    std::string build_time;

    [[nodiscard]] std::string to_string() const;
};

struct ProductBuildFacts {
    std::string product_version;
    std::string source_commit;
    std::string build_type;
    std::string target_arch;
};

[[nodiscard]] Version library_version() noexcept;
[[nodiscard]] BuildInfo build_info() noexcept;
[[nodiscard]] ProductBuildFacts product_build_facts();
[[nodiscard]] std::string product_version_banner(std::string_view component);

}  // namespace openocean
