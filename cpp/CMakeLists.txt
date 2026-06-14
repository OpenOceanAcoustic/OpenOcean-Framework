# =============================================================================
# OpenOcean C++ First — 顶层 CMake 构建配置
#
# 命名规范：
#   - target 名：snake_case（如 openocean_core）
#   - CMake 变量/选项：UPPER_SNAKE_CASE，统一前缀 OPENOCEAN_
#   - 文件命名：PascalCase 用于 CMake 模块，snake_case 用于源文件
#
# 依赖策略：
#   - 基础设施层只引入 header-only 或仅测试链接的第三方库
#   - 所有第三方库通过 FetchContent 自动拉取
#   - 大型依赖（NetCDF/Eigen）通过 vcpkg/conan 留给上层模块
# =============================================================================
cmake_minimum_required(VERSION 3.24)
project(openocean VERSION 0.1.0 LANGUAGES CXX)

# -----------------------------------------------------------------------------
# 构建选项与编译器设置
# -----------------------------------------------------------------------------
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(OpenOceanOptions)
include(OpenOceanCompilerSettings)

# -----------------------------------------------------------------------------
# 第三方依赖（FetchContent，仅 header-only 或测试专用）
# -----------------------------------------------------------------------------
include(FetchContent)

# Catch2 — 单元测试框架（仅链接到测试 target，不污染核心库）
FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        v3.7.1
)
FetchContent_MakeAvailable(Catch2)

# nlohmann/json — JSON 序列化（header-only，单头文件即可使用）
FetchContent_Declare(
    json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
)
FetchContent_MakeAvailable(json)

# -----------------------------------------------------------------------------
# openocean_core — 核心静态库
#   所有基础设施模块（base/memory/concurrency/resource/diagnostics/
#   logging/hashing/cache/runtime）统一编译到此 target 中
# -----------------------------------------------------------------------------
add_library(openocean_core STATIC)

target_include_directories(openocean_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(openocean_core
    PUBLIC
        nlohmann_json::nlohmann_json
)

target_compile_features(openocean_core PUBLIC cxx_std_20)

# -----------------------------------------------------------------------------
# 源文件搜集（递归包含 src/ 下所有 .cpp 文件）
#   随着模块增加，可拆分为按模块的 file(GLOB ...) 精确控制
# -----------------------------------------------------------------------------
file(GLOB_RECURSE OO_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
)

target_sources(openocean_core PRIVATE ${OO_SOURCES})

# -----------------------------------------------------------------------------
# 测试系统接入
# -----------------------------------------------------------------------------
include(OpenOceanTestSettings)

# -----------------------------------------------------------------------------
# 安装规则
# -----------------------------------------------------------------------------
include(GNUInstallDirs)
install(TARGETS openocean_core
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)
install(DIRECTORY include/openocean
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
