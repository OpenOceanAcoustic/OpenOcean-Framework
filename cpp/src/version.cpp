/// @file version.cpp
/// @brief Version 和 BuildInfo 的实现 — C++20 std::format。

#include "openocean/version.hpp"

#include <format>

namespace openocean {

std::string Version::to_string() const {
    return std::format("{}.{}.{}", major, minor, patch);
}

std::string BuildInfo::to_string() const {
    return std::format("OpenOcean {} | {} {} | {} | built {}",
        library_version().to_string(),
        compiler, compiler_version,
        build_type, build_time);
}

Version library_version() noexcept {
    return Version{0, 1, 0};
}

BuildInfo build_info() noexcept {
    BuildInfo info;
#if defined(__clang__)
    info.compiler = "Clang";
    info.compiler_version = std::format("{}.{}", __clang_major__, __clang_minor__);
#elif defined(__GNUC__)
    info.compiler = "GCC";
    info.compiler_version = std::format("{}.{}", __GNUC__, __GNUC_MINOR__);
#elif defined(_MSC_VER)
    info.compiler = "MSVC";
    info.compiler_version = std::format("{}", _MSC_VER);
#else
    info.compiler = "Unknown";
    info.compiler_version = "0.0";
#endif

#if defined(NDEBUG)
    info.build_type = "Release";
#else
    info.build_type = "Debug";
#endif

    info.build_time = std::format("{} {}", __DATE__, __TIME__);
    return info;
}

}  // namespace openocean
