/// @file version.cpp
/// @brief Version 和 BuildInfo 的实现 — C++20 std::format（降级兼容）。

#include "openocean/version.hpp"
#include "openocean/product_build.hpp"

#if __has_include(<format>)
#include <format>
#define OO_USE_STD_FORMAT 1
#else
#include <sstream>
#define OO_USE_STD_FORMAT 0
#endif

namespace openocean {

std::string Version::to_string() const {
#if OO_USE_STD_FORMAT
    return std::format("{}.{}.{}", major, minor, patch);
#else
    std::ostringstream oss;
    oss << major << '.' << minor << '.' << patch;
    return oss.str();
#endif
}

std::string BuildInfo::to_string() const {
#if OO_USE_STD_FORMAT
    return std::format("OpenOcean {} | {} {} | {} | built {}",
        library_version().to_string(), compiler,
        compiler_version, build_type, build_time);
#else
    std::ostringstream oss;
    oss << "OpenOcean " << library_version().to_string()
        << " | " << compiler << " " << compiler_version
        << " | " << build_type << " | built " << build_time;
    return oss.str();
#endif
}

Version library_version() noexcept {
    return Version{0, 0, 1};
}

ProductBuildFacts product_build_facts() {
    return ProductBuildFacts{
        OPENOCEAN_PRODUCT_VERSION,
        OPENOCEAN_SOURCE_COMMIT,
        OPENOCEAN_CONFIGURED_BUILD_TYPE,
        OPENOCEAN_TARGET_ARCH,
    };
}

std::string product_version_banner(std::string_view component) {
    return std::string(component) + " " + product_build_facts().product_version;
}

BuildInfo build_info() noexcept {
    BuildInfo info;
#if defined(__clang__)
    info.compiler = "Clang";
#if OO_USE_STD_FORMAT
    info.compiler_version = std::format("{}.{}", __clang_major__, __clang_minor__);
#else
    info.compiler_version = std::to_string(__clang_major__) + "." + std::to_string(__clang_minor__);
#endif
#elif defined(__GNUC__)
    info.compiler = "GCC";
#if OO_USE_STD_FORMAT
    info.compiler_version = std::format("{}.{}", __GNUC__, __GNUC_MINOR__);
#else
    info.compiler_version = std::to_string(__GNUC__) + "." + std::to_string(__GNUC_MINOR__);
#endif
#elif defined(_MSC_VER)
    info.compiler = "MSVC";
    info.compiler_version = std::to_string(_MSC_VER);
#else
    info.compiler = "Unknown";
    info.compiler_version = "0.0";
#endif

#if defined(NDEBUG)
    info.build_type = "Release";
#else
    info.build_type = "Debug";
#endif

#if OO_USE_STD_FORMAT
    info.build_time = std::format("{} {}", __DATE__, __TIME__);
#else
    info.build_time = std::string(__DATE__) + " " + __TIME__;
#endif
    return info;
}

}  // namespace openocean
