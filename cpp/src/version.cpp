/// @file version.cpp
/// @brief Version 和 BuildInfo 的实现。

#include "openocean/version.hpp"

#include <sstream>

namespace openocean {

// =============================================================================
// Version
// =============================================================================

std::string Version::to_string() const {
    std::ostringstream oss;
    oss << major << '.' << minor << '.' << patch;
    return oss.str();
}

// =============================================================================
// BuildInfo
// =============================================================================

std::string BuildInfo::to_string() const {
    std::ostringstream oss;
    oss << "OpenOcean " << library_version().to_string()
        << " | " << compiler << ' ' << compiler_version
        << " | " << build_type
        << " | built " << build_time;
    return oss.str();
}

// =============================================================================
// 自由函数
// =============================================================================

Version library_version() noexcept {
    return Version{0, 1, 0};
}

BuildInfo build_info() noexcept {
    BuildInfo info;
#if defined(__clang__)
    info.compiler = "Clang";
    info.compiler_version = std::to_string(__clang_major__) + '.'
                          + std::to_string(__clang_minor__);
#elif defined(__GNUC__)
    info.compiler = "GCC";
    info.compiler_version = std::to_string(__GNUC__) + '.'
                          + std::to_string(__GNUC_MINOR__);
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

    info.build_time = __DATE__ " " __TIME__;
    return info;
}

}  // namespace openocean
