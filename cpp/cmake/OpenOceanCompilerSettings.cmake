# =============================================================================
# OpenOcean 编译器设置
#
# 目标：
#   - C++20 标准，禁用编译器扩展
#   - 高警告级别 + 警告即错误（可配置）
#   - 支持 ASan / UBSan / TSan / 覆盖率插桩
#
# 平台支持：Windows (MSVC)、Linux (GCC/Clang)、macOS (AppleClang)
# =============================================================================

# --- C++ 标准 ---
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# --- 跨平台警告标志（GCC/Clang 通用） ---
add_compile_options(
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

# --- MSVC 专用标志 ---
if(MSVC)
    add_compile_options(
        /W4              # 高警告级别
        /permissive-     # 严格标准一致性
        /Zc:__cplusplus  # 正确的 __cplusplus 宏值
        /Zc:preprocessor # 符合标准的预处理器
    )
    # MSVC 对模板类中未引用形参的警告过于嘈杂，屏蔽之
    add_compile_options(/wd4100)
endif()

# --- 警告即错误 ---
if(OPENOCEAN_WERROR)
    if(MSVC)
        add_compile_options(/WX)
    else()
        add_compile_options(-Werror)
    endif()
endif()

# --- AddressSanitizer（内存越界、use-after-free、泄漏检测） ---
if(OPENOCEAN_ENABLE_ASAN)
    if(MSVC)
        add_compile_options(/fsanitize=address)
    else()
        add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address)
    endif()
endif()

# --- UndefinedBehaviorSanitizer（未定义行为检测） ---
if(OPENOCEAN_ENABLE_UBSAN)
    if(NOT MSVC)
        add_compile_options(-fsanitize=undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=undefined)
    endif()
endif()

# --- ThreadSanitizer（数据竞争检测） ---
if(OPENOCEAN_ENABLE_TSAN)
    if(NOT MSVC)
        add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
        add_link_options(-fsanitize=thread)
    endif()
endif()

# --- 代码覆盖率插桩（GCC/Clang） ---
if(OPENOCEAN_ENABLE_COVERAGE)
    if(NOT MSVC)
        add_compile_options(--coverage -fprofile-arcs -ftest-coverage)
        add_link_options(--coverage)
    endif()
endif()
