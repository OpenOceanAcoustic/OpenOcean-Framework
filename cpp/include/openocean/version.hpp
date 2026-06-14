#pragma once
/// @file version.hpp
/// @brief OpenOcean 库版本号与构建元信息。

#include <cstdint>
#include <string>

namespace openocean {

// =============================================================================
// Version — 语义化版本号（Semantic Versioning 2.0）
// =============================================================================

/// @brief 结构化的三段式版本号。
///
/// 命名规范：成员变量使用 snake_case_（尾下划线表示成员），
///           公共方法使用 snake_case。
///
/// 比较运算符为手动定义（避免依赖 C++20 operator<=>，兼容 GCC 8+）。
struct Version {
    std::uint32_t major = 0;   ///< 主版本号（不兼容的 API 变更）
    std::uint32_t minor = 1;   ///< 次版本号（向后兼容的新功能）
    std::uint32_t patch = 0;   ///< 修订号（向后兼容的 bug 修复）

    /// @brief 返回 "major.minor.patch" 格式的字符串。
    [[nodiscard]] std::string to_string() const;

    // --- 比较运算符（手动实现以保证 GCC 8 兼容性） ---

    [[nodiscard]] friend bool operator==(const Version& lhs, const Version& rhs) noexcept {
        return lhs.major == rhs.major
            && lhs.minor == rhs.minor
            && lhs.patch == rhs.patch;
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

// =============================================================================
// BuildInfo — 编译期构建元数据
// =============================================================================

/// @brief 编译时捕获的构建信息，用于审计和复现。
///
/// build_type 典型值："Debug"、"Release"、"RelWithDebInfo"。
/// build_time 使用 ISO-8601 格式（如 "2026-06-13T12:00:00Z"）。
struct BuildInfo {
    std::string compiler;          ///< 编译器标识（如 "GCC"、"MSVC"）
    std::string compiler_version;  ///< 编译器版本号（如 "14.3"）
    std::string build_type;        ///< 构建类型
    std::string build_time;        ///< 构建时间戳（ISO-8601）

    /// @brief 返回单行可读摘要。
    [[nodiscard]] std::string to_string() const;
};

// =============================================================================
// 自由函数
// =============================================================================

/// @brief 获取链接时的库版本号。
[[nodiscard]] Version library_version() noexcept;

/// @brief 获取编译时捕获的构建信息。
[[nodiscard]] BuildInfo build_info() noexcept;

}  // namespace openocean
