# =============================================================================
# OpenOcean 根目录 CMakeLists.txt — 根级质量门禁锚点
#
# 引用: AGENTS.md（构建验证命令）、执行方案/（M00 质量门禁）
#
# 实际 C++ 源码在 cpp/ 子目录。
# 根目录 CMakePresets.json 提供 canonical（通用、不硬编码路径）预设。
# 本机工具链路径请放入 cpp/CMakePresets.json（不入库）或 CMakeUserPresets.json。
# =============================================================================
cmake_minimum_required(VERSION 3.24)

file(STRINGS "${CMAKE_SOURCE_DIR}/VERSION" OPENOCEAN_PRODUCT_VERSION
     LIMIT_COUNT 1 ENCODING UTF-8)
string(STRIP "${OPENOCEAN_PRODUCT_VERSION}" OPENOCEAN_PRODUCT_VERSION)
if(NOT OPENOCEAN_PRODUCT_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+(-[0-9A-Za-z.-]+)?$")
    message(FATAL_ERROR "VERSION must contain one semantic product version")
endif()
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+"
       OPENOCEAN_PRODUCT_BASE_VERSION "${OPENOCEAN_PRODUCT_VERSION}")

project(OpenOceanFramework VERSION ${OPENOCEAN_PRODUCT_BASE_VERSION} LANGUAGES CXX)

execute_process(
    COMMAND git rev-parse HEAD
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    OUTPUT_VARIABLE OPENOCEAN_SOURCE_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
if(NOT OPENOCEAN_SOURCE_COMMIT)
    set(OPENOCEAN_SOURCE_COMMIT "unknown")
endif()

if(CMAKE_BUILD_TYPE)
    set(OPENOCEAN_CONFIGURED_BUILD_TYPE "${CMAKE_BUILD_TYPE}")
else()
    set(OPENOCEAN_CONFIGURED_BUILD_TYPE "multi-config")
endif()
if(CMAKE_SYSTEM_PROCESSOR)
    set(OPENOCEAN_TARGET_ARCH "${CMAKE_SYSTEM_PROCESSOR}")
else()
    set(OPENOCEAN_TARGET_ARCH "unknown")
endif()
configure_file(
    "${CMAKE_SOURCE_DIR}/cpp/cmake/OpenOceanProductBuild.hpp.in"
    "${CMAKE_BINARY_DIR}/generated/openocean/product_build.hpp"
    @ONLY)

enable_testing()

add_subdirectory(cpp)
