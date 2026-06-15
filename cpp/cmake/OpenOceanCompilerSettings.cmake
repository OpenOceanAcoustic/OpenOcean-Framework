# =============================================================================
# OpenOcean 编译器设置
#
# 目标：
#   - C++20 标准，禁用编译器扩展
#   - 高警告级别 + 警告即错误（可配置）
#   - 支持 ASan / UBSan / TSan / 覆盖率插桩
#
# 平台支持：Windows (MSVC)、Linux (GCC/Clang)、macOS (AppleClang)
#
# 关键：警告参数通过 oo_apply_compiler_warnings() 按 target 分派，
#       不使用全局 add_compile_options() 以避免污染第三方库。
# =============================================================================

# --- C++ 标准 ---
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# --- 编译器检测（日志可见） ---
if(MSVC)
    message(STATUS "编译器: MSVC ${MSVC_VERSION}")
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(STATUS "编译器: Clang ${CMAKE_CXX_COMPILER_VERSION}")
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
    message(STATUS "编译器: GCC ${CMAKE_CXX_COMPILER_VERSION}")
endif()

# -----------------------------------------------------------------------------
# oo_apply_compiler_warnings — 按 target 分派编译器警告
#   避免全局 add_compile_options 污染第三方库（Catch2, mimalloc 等）
# -----------------------------------------------------------------------------
function(oo_apply_compiler_warnings target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE
            /W4              # 高警告级别
            /permissive-     # 严格标准一致性
            /Zc:__cplusplus  # 正确的 __cplusplus 宏值
            /Zc:preprocessor # 符合标准的预处理器
            /wd4100          # 未引用形参（模板中过于嘈杂）
        )
        if(OPENOCEAN_WERROR)
            target_compile_options(${target_name} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target_name} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wnon-virtual-dtor
            -Wold-style-cast
            -Wcast-align
            -Wunused
            -Woverloaded-virtual
            -Wconversion
            -Wsign-conversion
            -Wnull-dereference
            -Wdouble-promotion
            -Wformat=2
        )
        if(OPENOCEAN_WERROR)
            target_compile_options(${target_name} PRIVATE -Werror)
        endif()
    endif()
endfunction()

# -----------------------------------------------------------------------------
# AddressSanitizer（内存越界、use-after-free、泄漏检测）
# -----------------------------------------------------------------------------
if(OPENOCEAN_ENABLE_ASAN)
    if(MSVC)
        add_compile_options(/fsanitize=address)
    else()
        add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address)
    endif()
endif()

# -----------------------------------------------------------------------------
# UndefinedBehaviorSanitizer（未定义行为检测）
# -----------------------------------------------------------------------------
if(OPENOCEAN_ENABLE_UBSAN)
    if(NOT MSVC)
        add_compile_options(-fsanitize=undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=undefined)
    endif()
endif()

# -----------------------------------------------------------------------------
# ThreadSanitizer（数据竞争检测）
# -----------------------------------------------------------------------------
if(OPENOCEAN_ENABLE_TSAN)
    if(NOT MSVC)
        add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
        add_link_options(-fsanitize=thread)
    endif()
endif()

# -----------------------------------------------------------------------------
# 代码覆盖率插桩（GCC/Clang）
# -----------------------------------------------------------------------------
if(OPENOCEAN_ENABLE_COVERAGE)
    if(NOT MSVC)
        add_compile_options(--coverage -fprofile-arcs -ftest-coverage)
        add_link_options(--coverage)
    endif()
endif()
