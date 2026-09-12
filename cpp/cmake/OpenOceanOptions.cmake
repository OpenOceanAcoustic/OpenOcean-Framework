# =============================================================================
# OpenOcean 构建选项
#
# 命名规范：
#   - option() 名称：UPPER_SNAKE_CASE，统一前缀 OPENOCEAN_
#   - 布尔选项默认值：Debug 模式下启用更多诊断工具
# =============================================================================

# --- 构建类型默认值 ---
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "构建类型 (Debug/Release/RelWithDebInfo/MinSizeRel)" FORCE)
endif()

# --- 测试开关 ---
option(OPENOCEAN_BUILD_TESTS "构建单元测试和集成测试" ON)

# --- 消毒器（Debug 模式下可选启用） ---
option(OPENOCEAN_ENABLE_ASAN  "启用 AddressSanitizer 内存错误检测"   OFF)
option(OPENOCEAN_ENABLE_UBSAN "启用 UndefinedBehaviorSanitizer 检测" OFF)
option(OPENOCEAN_ENABLE_TSAN  "启用 ThreadSanitizer 数据竞争检测"    OFF)

# --- 代码覆盖率 ---
option(OPENOCEAN_ENABLE_COVERAGE "启用代码覆盖率插桩（仅 GCC/Clang）" OFF)

# --- 严格编译 ---
option(OPENOCEAN_WERROR "将编译警告视为错误" ON)

# --- 联网依赖 ---
option(OPENOCEAN_ALLOW_NETWORK_DEPS "允许 CMake 配置时联网下载依赖（默认禁止）" OFF)

# --- 压力测试 ---
option(OPENOCEAN_BUILD_STRESS_TESTS "构建压力测试（默认关闭，CI 可选开启）" OFF)

# Copyable SDK currently targets MinGW; native Core builds remain independent.
option(OPENOCEAN_BUILD_SDK_BUNDLE "Build the MinGW SDK bundle" ${MINGW})
