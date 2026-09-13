# =============================================================================
# OpenOcean 测试系统配置 — Catch2 + CTest 集成
#
# 测试分类（Catch2 标签 + CTest 标签双层门禁）：
#   [smoke]        → 冒烟测试，每次提交必须通过  （CTest: smoke）
#   [unit]         → 单元测试                       （CTest: unit）
#   [.stress]      → 压力测试，仅 CI/手动 开启      （CTest: stress）
#   [.integration] → 集成测试（未来跨模块）          （CTest: integration）
#
# 使用方式：
#   每个模块的测试源文件放入 cpp/tests/unit/<module>/ 目录
#   文件名规范：test_<被测模块>_<场景>.cpp
#   CMake 自动发现并注册所有 tests/unit/*.cpp 为独立测试可执行文件
#
# 标签过滤规则：
#   - [.stress] 使用 Catch2 hidden tag，默认不运行
#   - OPENOCEAN_BUILD_STRESS_TESTS=ON 时，CTest 对含 [.stress] 的可执行文件
#     传递 "[stress]" 过滤参数，激活被隐藏的压力测试
# =============================================================================

if(NOT OPENOCEAN_BUILD_TESTS)
    return()
endif()

enable_testing()

# -----------------------------------------------------------------------------
# 辅助函数：解析测试源码中的 Catch2 标签
#   从 TEST_CASE / SCENARIO 宏中提取所有 [tag] 和 [.tag]
#   返回标签列表（含前导点）
# -----------------------------------------------------------------------------
function(oo_extract_catch2_tags out_var source_file)
    set(tags "")
    if(EXISTS "${source_file}")
        file(STRINGS "${source_file}" tag_lines REGEX "TEST_CASE|SCENARIO")
        foreach(line ${tag_lines})
            # 匹配 "[xxx]" 或 "[.xxx]" 格式的标签
            string(REGEX MATCHALL "\\[(\\.?[a-zA-Z_][a-zA-Z0-9_]*)\\]" matches "${line}")
            foreach(match ${matches})
                # 去掉方括号得到纯标签文本
                string(REGEX REPLACE "\\[(\\.?[a-zA-Z_][a-zA-Z0-9_]*)\\]" "\\1" tag "${match}")
                list(APPEND tags "${tag}")
            endforeach()
        endforeach()
    endif()
    if(tags)
        list(REMOVE_DUPLICATES tags)
    endif()
    set(${out_var} "${tags}" PARENT_SCOPE)
endfunction()

# -----------------------------------------------------------------------------
# 辅助宏：添加 OpenOcean 单元测试可执行文件
#   oo_add_test(<name> <source1> [<source2> ...])
#
#   每个测试可执行文件自动链接：
#     - openocean_core（被测库）
#     - Catch2WithMain（自带 main 函数）
#
#   自动解析源文件中的 Catch2 标签并映射为 CTest 标签。
#   当 OPENOCEAN_BUILD_STRESS_TESTS=ON 且源文件含 [.stress] 标签时，
#   自动传递 "[stress]" 参数激活隐藏的压力测试。
# -----------------------------------------------------------------------------
macro(oo_add_test name)
    add_executable(${name} ${ARGN})
    get_property(_module GLOBAL PROPERTY "OPENOCEAN_TEST_MODULE_${name}")
    if(NOT _module)
        set(_module openocean_core)
    endif()
    target_link_libraries(${name}
        PRIVATE
            ${_module}
            Catch2WithMain
    )
    # Integration fixtures may compile graphs without widening the module's dependencies.
    if("${name}" MATCHES "^test_(command_runtime|python_worker|protocol_worker_runtime|hybrid_token_executor)$")
        target_link_libraries(${name} PRIVATE openocean_compiler)
    endif()
    target_include_directories(${name}
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_compile_features(${name} PRIVATE cxx_std_20)
    oo_apply_compiler_warnings(${name})

    # --- 解析 Catch2 标签，映射为 CTest 标签 ---
    set(_ctest_labels "")
    set(_has_stress_tag FALSE)
    set(_has_integration_tag FALSE)

    foreach(_src ${ARGN})
        oo_extract_catch2_tags(_tags "${_src}")
        foreach(_tag ${_tags})
            # Catch2 hidden tag [.stress] → CTest label "stress"
            if(_tag STREQUAL ".stress")
                set(_has_stress_tag TRUE)
                list(APPEND _ctest_labels "stress")
            elseif(_tag STREQUAL ".integration")
                set(_has_integration_tag TRUE)
                list(APPEND _ctest_labels "integration")
            elseif(_tag STREQUAL "smoke")
                list(APPEND _ctest_labels "smoke")
            elseif(_tag STREQUAL "unit")
                list(APPEND _ctest_labels "unit")
            else()
                # 其他标签按原样加入（去前导点）
                string(REGEX REPLACE "^\\.(.*)" "\\1" _clean_tag "${_tag}")
                list(APPEND _ctest_labels "${_clean_tag}")
            endif()
        endforeach()
    endforeach()

    # --- 注册 CTest 测试 ---
    if(_has_stress_tag AND OPENOCEAN_BUILD_STRESS_TESTS)
        # 显式传递 "[stress]" 激活 Catch2 hidden tag
        add_test(NAME ${name} COMMAND ${name} "[stress]")
        message(STATUS "  压力测试: ${name} (启用 — 传递 [stress] 过滤器)")
    else()
        add_test(NAME ${name} COMMAND ${name})
        if(_has_stress_tag)
            message(STATUS "  压力测试: ${name} (跳过 — OPENOCEAN_BUILD_STRESS_TESTS=OFF)")
        endif()
    endif()

    # --- 设置 CTest 标签（用于 ctest -L 过滤） ---
    if(_ctest_labels)
        set_tests_properties(${name} PROPERTIES LABELS "${_ctest_labels}")
    endif()
    if(MINGW)
        get_filename_component(_oo_compiler_bin_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set_tests_properties(${name} PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_oo_compiler_bin_dir}"
        )
    endif()
endmacro()

# -----------------------------------------------------------------------------
# 自动发现 unit/ 目录测试（manual/ 不自动注册）
# -----------------------------------------------------------------------------
file(GLOB_RECURSE OO_TEST_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/*.cpp"
)

foreach(test_src ${OO_TEST_SOURCES})
    get_filename_component(test_name ${test_src} NAME_WE)
    oo_add_test(${test_name} ${test_src})
endforeach()

# -----------------------------------------------------------------------------
# 门禁辅助信息输出
# -----------------------------------------------------------------------------
message(STATUS "测试门禁配置:")
message(STATUS "  冒烟测试:       ctest -L smoke")
message(STATUS "  默认运行:       ctest (Catch2 自动跳过 [.stress])")
message(STATUS "  压力测试:       -DOPENOCEAN_BUILD_STRESS_TESTS=ON && ctest -L stress")
message(STATUS "  排除可执行文件: ctest -E '(stress)' (跳过含压力测试的整个可执行文件)")
message(STATUS "  项目预设:       cmake --preset gcc-debug && cmake --build build")
