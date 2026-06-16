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

project(OpenOceanFramework LANGUAGES CXX)

enable_testing()

add_subdirectory(cpp)
