# =============================================================================
# OpenOcean 测试系统配置 — Catch2 + CTest 集成
#
# 使用方式：
#   每个模块的测试源文件放入 cpp/tests/<module>/ 目录
#   文件名规范：test_<被测模块>_<场景>.cpp
#   CMake 自动发现并注册所有 tests/*.cpp 为独立测试可执行文件
# =============================================================================

if(NOT OPENOCEAN_BUILD_TESTS)
    return()
endif()

enable_testing()

# -----------------------------------------------------------------------------
# 辅助宏：添加 OpenOcean 单元测试可执行文件
#   oo_add_test(<name> <source1> [<source2> ...])
#
#   每个测试可执行文件自动链接：
#     - openocean_core（被测库）
#     - Catch2WithMain（自带 main 函数）
# -----------------------------------------------------------------------------
macro(oo_add_test name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name}
        PRIVATE
            openocean_core
            Catch2WithMain
    )
    target_include_directories(${name}
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_compile_features(${name} PRIVATE cxx_std_20)
    oo_apply_compiler_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
endmacro()

# -----------------------------------------------------------------------------
# 自动发现 unit/ 目录测试（manual/ 不自动注册）
# -----------------------------------------------------------------------------
file(GLOB_RECURSE OO_TEST_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/*.cpp"
)

foreach(test_src ${OO_TEST_SOURCES})
    get_filename_component(test_name ${test_src} NAME_WE)
    oo_add_test(${test_name} ${test_src})
endforeach()
