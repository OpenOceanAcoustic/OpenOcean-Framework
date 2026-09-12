# =============================================================================
# OpenOcean C++ First — 顶层 CMake 构建配置
#
# 第三方依赖策略（third-party/ 目录）：
#   - include/  → header-only 库（Eigen, nlohmann, pybind11）
#                 直接作为 include 路径，无需编译
#   - src/      → 需编译的库（mimalloc）
#                 通过 add_subdirectory 构建为静态库
#   - 不再使用 FetchContent（依赖已本地化到 third-party/）
#   - Catch2 保留 FetchContent（仅测试链接，不污染核心库）
# =============================================================================
cmake_minimum_required(VERSION 3.24)

# -----------------------------------------------------------------------------
# 路径常量
# -----------------------------------------------------------------------------
set(OO_ROOT    "${CMAKE_CURRENT_SOURCE_DIR}")
set(OO_3RDPARTY "${OO_ROOT}/third-party")
set(OO_3RD_INC "${OO_3RDPARTY}/include")
set(OO_3RD_SRC "${OO_3RDPARTY}/src")
set(OPENOCEAN_PRODUCT_BIN_ROOT "${CMAKE_SOURCE_DIR}/bin" CACHE PATH
    "Root directory for assembled OpenOcean product artifacts")
get_filename_component(OO_PRODUCT_BIN_ROOT
    "${OPENOCEAN_PRODUCT_BIN_ROOT}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
set(OO_CORE_BIN_DIR "${OO_PRODUCT_BIN_ROOT}/core")
set(OO_RUNTIME_BIN_DIR "${OO_PRODUCT_BIN_ROOT}/runtime")
set(OO_BUILDER_BIN_DIR "${OO_PRODUCT_BIN_ROOT}/builder")
set(OO_INSTALLER_BIN_DIR "${OO_PRODUCT_BIN_ROOT}/installer")
set(OO_SDK_BUNDLE_DIR "${OO_PRODUCT_BIN_ROOT}/sdk")

function(oo_set_runtime_output target output_dir)
    set_target_properties(${target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${output_dir}"
    )
endfunction()

function(oo_set_archive_output target output_dir)
    set_target_properties(${target} PROPERTIES
        ARCHIVE_OUTPUT_DIRECTORY "${output_dir}"
        LIBRARY_OUTPUT_DIRECTORY "${output_dir}"
    )
endfunction()

function(oo_copy_mingw_runtime_dlls target)
    if(MINGW)
        get_filename_component(_oo_compiler_bin_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        foreach(_oo_dll IN ITEMS
                libgcc_s_seh-1.dll
                libstdc++-6.dll
                libwinpthread-1.dll
                libyaml-cpp.dll
                libarchive-13.dll
                libb2-1.dll
                libbz2-1.dll
                libcrypto-3-x64.dll
                libexpat-1.dll
                libiconv-2.dll
                liblz4.dll
                liblzma-5.dll
                libzstd.dll
                zlib1.dll)
            if(EXISTS "${_oo_compiler_bin_dir}/${_oo_dll}")
                add_custom_command(TARGET ${target} POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                            "${_oo_compiler_bin_dir}/${_oo_dll}"
                            "$<TARGET_FILE_DIR:${target}>/${_oo_dll}"
                    VERBATIM)
            endif()
        endforeach()
    endif()
endfunction()

# -----------------------------------------------------------------------------
# 构建选项与编译器设置
# -----------------------------------------------------------------------------
list(APPEND CMAKE_MODULE_PATH "${OO_ROOT}/cmake")
include(OpenOceanOptions)
include(OpenOceanCompilerSettings)

# -----------------------------------------------------------------------------
# 测试框架 Catch2 v3（本地构建, third-party/src/catch2/）
# -----------------------------------------------------------------------------
set(CATCH2_DIR "${OO_3RD_SRC}/catch2")
if(EXISTS "${CATCH2_DIR}/CMakeLists.txt")
    add_subdirectory("${CATCH2_DIR}" "${CMAKE_BINARY_DIR}/catch2"
                     EXCLUDE_FROM_ALL)
    message(STATUS "测试框架: Catch2 (本地构建)")
else()
    # 降级: 根据 OPENOCEAN_ALLOW_NETWORK_DEPS 决定是否联网
    if(NOT OPENOCEAN_ALLOW_NETWORK_DEPS)
        message(FATAL_ERROR
            "Catch2 未在 third-party/src/catch2/ 中找到，且 OPENOCEAN_ALLOW_NETWORK_DEPS=OFF。\n"
            "请将 Catch2 v3 源码放入 cpp/third-party/src/catch2/，\n"
            "或设置 -DOPENOCEAN_ALLOW_NETWORK_DEPS=ON 允许联网下载。")
    endif()
    include(FetchContent)
    FetchContent_Declare(Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.7.1)
    FetchContent_MakeAvailable(Catch2)
    message(STATUS "测试框架: Catch2 (FetchContent 降级)")
endif()

# -----------------------------------------------------------------------------
# header-only 第三方库（无编译，仅 include 路径）
#
#   路径映射：
#     third-party/include/eigen    → #include <Eigen/Core>
#     third-party/include/nlohmann → #include <nlohmann/json.hpp>
#     third-party/include/xxhash   → #include <xxhash.h>
#
#   设计决策（P1 修复）：
#     nlohmann 已进入 Schema/Manifest 公共 ADL 签名，因此 third-party/include
#     需要作为 PUBLIC include 以支持 <nlohmann/json_fwd.hpp> 的内部路径。
#     pybind11 仍不被 openocean_core 公共头引用，仅供 M09+ Python Worker
#     层通过 PRIVATE include 按需使用。
# -----------------------------------------------------------------------------
set(OO_PUBLIC_HEADERONLY_INCLUDES
    "${OO_3RD_INC}"
    "${OO_3RD_INC}/eigen"
    "${OO_3RD_INC}/nlohmann"
    "${OO_3RD_INC}/xxhash"
)

set(OO_PRIVATE_HEADERONLY_INCLUDES
    "${OO_3RD_INC}"
)

# Python Worker 依赖（仅 M09+ 使用时链接，不作为 core PUBLIC）
set(OO_PYTHON_INCLUDES
    "${OO_3RD_INC}/pybind11"
)

# -----------------------------------------------------------------------------
# 需编译的第三方库 — mimalloc（MIT 协议，微软高性能内存分配器）
# -----------------------------------------------------------------------------
set(MIMALLOC_DIR "${OO_3RD_SRC}/mimalloc")
set(OO_USE_MIMALLOC OFF)

if(EXISTS "${MIMALLOC_DIR}/CMakeLists.txt")
    set(MI_BUILD_SHARED OFF  CACHE BOOL "" FORCE)
    set(MI_BUILD_OBJECT OFF  CACHE BOOL "" FORCE)
    set(MI_BUILD_TESTS  OFF  CACHE BOOL "" FORCE)
    set(MI_INSTALL       OFF  CACHE BOOL "" FORCE)
    add_subdirectory("${MIMALLOC_DIR}" "${CMAKE_BINARY_DIR}/mimalloc"
                     EXCLUDE_FROM_ALL)
    set(OO_USE_MIMALLOC ON)
    message(STATUS "第三方库: mimalloc (本地构建, ${MIMALLOC_DIR})")
else()
    message(STATUS "第三方库: mimalloc 未找到 → MemoryPool 降级 std::malloc")
endif()

# -----------------------------------------------------------------------------
# openocean_core — 核心静态库
# -----------------------------------------------------------------------------
find_package(yaml-cpp CONFIG REQUIRED)
get_filename_component(OO_TOOLCHAIN_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
get_filename_component(OO_TOOLCHAIN_PREFIX "${OO_TOOLCHAIN_BIN}" DIRECTORY)
find_path(OO_LIBARCHIVE_INCLUDE_DIR archive.h
    HINTS "${OO_TOOLCHAIN_PREFIX}/include")
find_library(OO_LIBARCHIVE_LIBRARY NAMES archive libarchive
    HINTS "${OO_TOOLCHAIN_PREFIX}/lib")
if(NOT OO_LIBARCHIVE_INCLUDE_DIR OR NOT OO_LIBARCHIVE_LIBRARY)
    message(FATAL_ERROR "libarchive is required (install the matching MSYS2 UCRT package)")
endif()
add_library(OpenOceanLibArchive UNKNOWN IMPORTED)
set_target_properties(OpenOceanLibArchive PROPERTIES
    IMPORTED_LOCATION "${OO_LIBARCHIVE_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${OO_LIBARCHIVE_INCLUDE_DIR}")
message(STATUS "Third-party library: yaml-cpp (system package)")
message(STATUS "Third-party library: libarchive (system package)")

add_library(openocean_core STATIC)
oo_set_archive_output(openocean_core "${OO_CORE_BIN_DIR}/lib")

target_include_directories(openocean_core
    PUBLIC
        "${OO_ROOT}/include"
    PRIVATE
        "${CMAKE_BINARY_DIR}/generated"
)

target_include_directories(openocean_core
    SYSTEM PUBLIC
        ${OO_PUBLIC_HEADERONLY_INCLUDES}
)

target_include_directories(openocean_core
    SYSTEM PRIVATE
        ${OO_PRIVATE_HEADERONLY_INCLUDES}
)

target_compile_features(openocean_core PUBLIC cxx_std_20)
oo_apply_compiler_warnings(openocean_core)

if(OO_USE_MIMALLOC)
    target_link_libraries(openocean_core PUBLIC mimalloc-static)
    target_compile_definitions(openocean_core PUBLIC OPENOCEAN_USE_MIMALLOC)
    if(MINGW)
        target_compile_definitions(mimalloc-static PRIVATE ERROR_COMMITMENT_MINIMUM=0)
    endif()
endif()

target_link_libraries(openocean_core PUBLIC yaml-cpp::yaml-cpp OpenOceanLibArchive)

# -----------------------------------------------------------------------------
# 源文件
# -----------------------------------------------------------------------------
file(GLOB_RECURSE OO_SOURCES CONFIGURE_DEPENDS "${OO_ROOT}/src/*.cpp")
target_sources(openocean_core PRIVATE ${OO_SOURCES})

# -----------------------------------------------------------------------------
# openocean_cli - product command-line entrypoint
# -----------------------------------------------------------------------------
add_executable(openocean_cli
    "${OO_ROOT}/tools/openocean_cli/main.cpp"
)
target_link_libraries(openocean_cli PRIVATE openocean_core)
target_compile_features(openocean_cli PRIVATE cxx_std_20)
oo_apply_compiler_warnings(openocean_cli)
oo_set_runtime_output(openocean_cli "${OO_CORE_BIN_DIR}")
oo_copy_mingw_runtime_dlls(openocean_cli)

add_executable(openocean_app_host
    "${OO_ROOT}/tools/openocean_app_host/main.cpp"
)
target_link_libraries(openocean_app_host PRIVATE openocean_core)
target_compile_features(openocean_app_host PRIVATE cxx_std_20)
oo_apply_compiler_warnings(openocean_app_host)
oo_set_runtime_output(openocean_app_host "${OO_CORE_BIN_DIR}")
oo_copy_mingw_runtime_dlls(openocean_app_host)

add_executable(openocean_runtime_host
    "${OO_ROOT}/tools/openocean_runtime_host/main.cpp"
)
target_link_libraries(openocean_runtime_host PRIVATE openocean_core)
target_compile_features(openocean_runtime_host PRIVATE cxx_std_20)
oo_apply_compiler_warnings(openocean_runtime_host)
oo_set_runtime_output(openocean_runtime_host "${OO_RUNTIME_BIN_DIR}")
oo_copy_mingw_runtime_dlls(openocean_runtime_host)

add_executable(openocean_plugin_builder
    "${OO_ROOT}/tools/openocean_plugin_builder/main.cpp"
)
target_link_libraries(openocean_plugin_builder PRIVATE openocean_core)
target_compile_features(openocean_plugin_builder PRIVATE cxx_std_20)
oo_apply_compiler_warnings(openocean_plugin_builder)
oo_set_runtime_output(openocean_plugin_builder "${OO_BUILDER_BIN_DIR}")
oo_copy_mingw_runtime_dlls(openocean_plugin_builder)

add_executable(openocean_plugin_installer
    "${OO_ROOT}/tools/openocean_plugin_installer/main.cpp"
)
target_link_libraries(openocean_plugin_installer PRIVATE openocean_core)
target_compile_features(openocean_plugin_installer PRIVATE cxx_std_20)
oo_apply_compiler_warnings(openocean_plugin_installer)
if(MINGW)
    target_link_options(openocean_plugin_installer PRIVATE -municode)
endif()
oo_set_runtime_output(openocean_plugin_installer "${OO_INSTALLER_BIN_DIR}")
oo_copy_mingw_runtime_dlls(openocean_plugin_installer)

add_executable(openocean_apkg_validator
    "${OO_ROOT}/tools/openocean_apkg_validator/main.cpp"
)
target_link_libraries(openocean_apkg_validator PRIVATE openocean_core)
target_compile_features(openocean_apkg_validator PRIVATE cxx_std_20)
oo_apply_compiler_warnings(openocean_apkg_validator)
oo_set_runtime_output(openocean_apkg_validator "${OO_BUILDER_BIN_DIR}")
oo_copy_mingw_runtime_dlls(openocean_apkg_validator)

if(OPENOCEAN_BUILD_TESTS)
  if(OPENOCEAN_BUILD_SDK_BUNDLE)
    add_test(NAME test_sdk_cmake_bundle
        COMMAND "${CMAKE_COMMAND}"
            "-DSOURCE_DIR=${OO_ROOT}/tests/integration/sdk_bundle_smoke"
            "-DBINARY_DIR=${CMAKE_BINARY_DIR}/sdk_bundle_smoke"
            "-DSDK_DIR=${OO_SDK_BUNDLE_DIR}"
            "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
            -P "${OO_ROOT}/tests/integration/run_sdk_bundle_smoke.cmake")
    set_tests_properties(test_sdk_cmake_bundle PROPERTIES LABELS "sdk;integration")
  endif()
    execute_process(
        COMMAND git rev-parse HEAD
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        OUTPUT_VARIABLE OO_GIT_COMMIT
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
    if(NOT OO_GIT_COMMIT)
        set(OO_GIT_COMMIT "unknown")
    endif()
    add_executable(openocean_reliability_runner
        "${OO_ROOT}/tools/openocean_reliability_runner/main.cpp"
    )
    target_link_libraries(openocean_reliability_runner PRIVATE openocean_core)
    target_compile_features(openocean_reliability_runner PRIVATE cxx_std_20)
    target_compile_definitions(openocean_reliability_runner PRIVATE
        "OO_GIT_COMMIT=\"${OO_GIT_COMMIT}\""
    )
    oo_apply_compiler_warnings(openocean_reliability_runner)
    oo_set_runtime_output(openocean_reliability_runner "${OO_CORE_BIN_DIR}")
    oo_copy_mingw_runtime_dlls(openocean_reliability_runner)
endif()

configure_file("${OO_ROOT}/sdk/README.md"
               "${CMAKE_BINARY_DIR}/openocean_sdk_README.md"
               COPYONLY)

if(OPENOCEAN_BUILD_SDK_BUNDLE)
if(NOT MINGW)
    message(FATAL_ERROR "Copyable SDK bundles currently require MinGW")
endif()
add_custom_target(openocean_sdk_bundle ALL
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${OO_SDK_BUNDLE_DIR}"
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "${OO_SDK_BUNDLE_DIR}/include"
            "${OO_SDK_BUNDLE_DIR}/third-party/include"
            "${OO_SDK_BUNDLE_DIR}/lib"
            "${OO_SDK_BUNDLE_DIR}/cmake"
            "${OO_SDK_BUNDLE_DIR}/runtime"
            "${OO_SDK_BUNDLE_DIR}/tools"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${OO_ROOT}/include/openocean"
            "${OO_SDK_BUNDLE_DIR}/include/openocean"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${OO_3RD_INC}/nlohmann"
            "${OO_SDK_BUNDLE_DIR}/third-party/include/nlohmann"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:openocean_core>"
            "${OO_SDK_BUNDLE_DIR}/lib/$<TARGET_FILE_NAME:openocean_core>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:mimalloc-static>"
            "${OO_SDK_BUNDLE_DIR}/lib/$<TARGET_FILE_NAME:mimalloc-static>"
    COMMAND ${CMAKE_COMMAND}
            "-DTOOLCHAIN_PREFIX=${OO_TOOLCHAIN_PREFIX}"
            "-DSDK_ROOT=${OO_SDK_BUNDLE_DIR}"
            -P "${CMAKE_SOURCE_DIR}/cmake/OpenOceanStageSdkDependencies.cmake"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${OO_ROOT}/sdk/OpenOceanSDKConfig.cmake"
            "${OO_SDK_BUNDLE_DIR}/cmake/OpenOceanSDKConfig.cmake"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${OO_ROOT}/sdk/OpenOceanPluginSpecExporter.cpp.in"
            "${OO_SDK_BUNDLE_DIR}/cmake/OpenOceanPluginSpecExporter.cpp.in"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${OO_ROOT}/sdk/OpenOceanCppModelSpecExporter.cpp.in"
            "${OO_SDK_BUNDLE_DIR}/cmake/OpenOceanCppModelSpecExporter.cpp.in"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${OO_ROOT}/sdk/OpenOceanCppModelWorkerMain.cpp.in"
            "${OO_SDK_BUNDLE_DIR}/cmake/OpenOceanCppModelWorkerMain.cpp.in"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "$<TARGET_FILE_DIR:openocean_plugin_builder>"
            "${OO_SDK_BUNDLE_DIR}/tools"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "$<TARGET_FILE_DIR:openocean_plugin_installer>"
            "${OO_SDK_BUNDLE_DIR}/tools"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "$<TARGET_FILE_DIR:openocean_apkg_validator>"
            "${OO_SDK_BUNDLE_DIR}/tools"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_BINARY_DIR}/openocean_sdk_README.md"
            "${OO_SDK_BUNDLE_DIR}/README.md"
    DEPENDS openocean_core openocean_plugin_builder openocean_plugin_installer openocean_apkg_validator
    COMMENT "Generate copyable OpenOcean SDK bundle at ${OO_SDK_BUNDLE_DIR}"
    VERBATIM
)

endif()

# -----------------------------------------------------------------------------
# 测试
# -----------------------------------------------------------------------------
include(OpenOceanTestSettings)

if(OPENOCEAN_BUILD_TESTS)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    set(OO_TEST_PYTHON_EXECUTABLE "")
    if(Python3_Interpreter_FOUND)
        file(TO_CMAKE_PATH "${Python3_EXECUTABLE}" OO_TEST_PYTHON_EXECUTABLE)
        message(STATUS "Python Worker tests: ${OO_TEST_PYTHON_EXECUTABLE}")
    else()
        message(STATUS "Python Worker tests: Python3 interpreter not found; tests will skip")
    endif()

    add_executable(oo_command_mock_tool
        "${OO_ROOT}/tests/helpers/command_mock_tool.cpp"
    )
    target_compile_features(oo_command_mock_tool PRIVATE cxx_std_20)
    oo_apply_compiler_warnings(oo_command_mock_tool)

    add_executable(oo_process_pool_mock_worker
        "${OO_ROOT}/tests/helpers/process_pool_mock_worker.cpp"
    )
    target_link_libraries(oo_process_pool_mock_worker PRIVATE openocean_core)
    target_compile_features(oo_process_pool_mock_worker PRIVATE cxx_std_20)
    oo_apply_compiler_warnings(oo_process_pool_mock_worker)

    if(TARGET test_command_runtime)
        add_dependencies(test_command_runtime oo_command_mock_tool)
        target_compile_definitions(test_command_runtime PRIVATE
            "OO_COMMAND_MOCK_TOOL_PATH=\"$<TARGET_FILE:oo_command_mock_tool>\""
        )
    endif()

    if(TARGET test_process_pool)
        add_dependencies(test_process_pool oo_process_pool_mock_worker)
        target_compile_definitions(test_process_pool PRIVATE
            "OO_PROCESS_POOL_MOCK_WORKER_PATH=\"$<TARGET_FILE:oo_process_pool_mock_worker>\""
        )
    endif()

    if(TARGET test_reliability_runner)
        add_dependencies(test_reliability_runner
            openocean_reliability_runner
            oo_process_pool_mock_worker)
        target_compile_definitions(test_reliability_runner PRIVATE
            "OO_RELIABILITY_RUNNER_PATH=\"$<TARGET_FILE:openocean_reliability_runner>\""
            "OO_PROCESS_POOL_MOCK_WORKER_PATH=\"$<TARGET_FILE:oo_process_pool_mock_worker>\""
        )
    endif()

    if(TARGET test_protocol_worker_runtime)
        add_dependencies(test_protocol_worker_runtime oo_process_pool_mock_worker)
        target_compile_definitions(test_protocol_worker_runtime PRIVATE
            "OO_PROCESS_POOL_MOCK_WORKER_PATH=\"$<TARGET_FILE:oo_process_pool_mock_worker>\""
        )
    endif()

    if(TARGET test_runtime_resolver)
        add_dependencies(test_runtime_resolver oo_process_pool_mock_worker)
        target_compile_definitions(test_runtime_resolver PRIVATE
            "OO_PROCESS_POOL_MOCK_WORKER_PATH=\"$<TARGET_FILE:oo_process_pool_mock_worker>\""
        )
    endif()

    if(TARGET test_apkg_certification)
        add_dependencies(test_apkg_certification oo_process_pool_mock_worker)
        target_compile_definitions(test_apkg_certification PRIVATE
            "OO_PROCESS_POOL_MOCK_WORKER_PATH=\"$<TARGET_FILE:oo_process_pool_mock_worker>\""
        )
    endif()

    if(TARGET test_openocean_cli)
        get_filename_component(OO_WORKSPACE_ROOT "${CMAKE_SOURCE_DIR}/.." ABSOLUTE)
        add_dependencies(test_openocean_cli
            openocean_app_host
            openocean_runtime_host
            openocean_reliability_runner
            openocean_plugin_builder
            openocean_plugin_installer
            openocean_apkg_validator
            oo_command_mock_tool
            oo_process_pool_mock_worker)
        target_compile_definitions(test_openocean_cli PRIVATE
            "OO_APP_HOST_PATH=\"$<TARGET_FILE:openocean_app_host>\""
            "OO_RUNTIME_HOST_PATH=\"$<TARGET_FILE:openocean_runtime_host>\""
            "OO_RELIABILITY_RUNNER_PATH=\"$<TARGET_FILE:openocean_reliability_runner>\""
            "OO_PLUGIN_BUILDER_PATH=\"$<TARGET_FILE:openocean_plugin_builder>\""
            "OO_PLUGIN_INSTALLER_PATH=\"$<TARGET_FILE:openocean_plugin_installer>\""
            "OO_APKG_VALIDATOR_PATH=\"$<TARGET_FILE:openocean_apkg_validator>\""
            "OO_PROCESS_POOL_MOCK_WORKER_PATH=\"$<TARGET_FILE:oo_process_pool_mock_worker>\""
            "OO_COMMAND_MOCK_TOOL_PATH=\"$<TARGET_FILE:oo_command_mock_tool>\""
        )
    endif()

    if(TARGET test_openocean_engine)
        add_dependencies(test_openocean_engine oo_process_pool_mock_worker oo_command_mock_tool)
        target_compile_definitions(test_openocean_engine PRIVATE
            "OO_COMMAND_MOCK_TOOL_PATH=\"$<TARGET_FILE:oo_command_mock_tool>\""
            "OO_PROCESS_POOL_MOCK_WORKER_PATH=\"$<TARGET_FILE:oo_process_pool_mock_worker>\""
        )
    endif()

    if(TARGET test_openocean_app_host)
        add_dependencies(test_openocean_app_host
            openocean_app_host
            oo_process_pool_mock_worker)
        target_compile_definitions(test_openocean_app_host PRIVATE
            "OO_APP_HOST_PATH=\"$<TARGET_FILE:openocean_app_host>\""
            "OO_PROCESS_POOL_MOCK_WORKER_PATH=\"$<TARGET_FILE:oo_process_pool_mock_worker>\""
        )
    endif()

    if(TARGET test_python_worker)
        target_compile_definitions(test_python_worker PRIVATE
            "OO_PYTHON_EXECUTABLE_PATH=\"${OO_TEST_PYTHON_EXECUTABLE}\""
            "OO_PYTHON_MOCK_WORKER_PATH=\"${OO_ROOT}/tests/helpers/python_mock_worker.py\""
        )
    endif()
endif()

# -----------------------------------------------------------------------------
# 代码覆盖率报告（仅 GCC/Clang, 需 -DOPENOCEAN_ENABLE_COVERAGE=ON）
# -----------------------------------------------------------------------------
if(OPENOCEAN_ENABLE_COVERAGE AND CMAKE_COMPILER_IS_GNUCXX)
    find_package(Perl QUIET)
    find_program(GCOV gcov)
    find_program(LCOV lcov)
    find_program(GENHTML genhtml)
    set(OO_COVERAGE_TOOLS_AVAILABLE OFF)

    if(LCOV AND GENHTML AND GCOV)
        set(OO_LCOV_COMMAND "${LCOV}")
        set(OO_GENHTML_COMMAND "${GENHTML}")
        set(OO_COVERAGE_CAPTURE_DIR "${CMAKE_BINARY_DIR}/cpp/CMakeFiles/openocean_core.dir")
        set(OO_COVERAGE_ENV_PATH "$ENV{PATH}")
        set(OO_COVERAGE_TOOLS_AVAILABLE ON)
        get_filename_component(OO_LCOV_EXT "${LCOV}" LAST_EXT)
        get_filename_component(OO_GENHTML_EXT "${GENHTML}" LAST_EXT)
        string(TOLOWER "${OO_LCOV_EXT}" OO_LCOV_EXT)
        string(TOLOWER "${OO_GENHTML_EXT}" OO_GENHTML_EXT)

        if(OO_LCOV_EXT STREQUAL "" OR OO_GENHTML_EXT STREQUAL "")
            if(PERL_FOUND)
                set(OO_LCOV_COMMAND "${PERL_EXECUTABLE}" "${LCOV}")
                set(OO_GENHTML_COMMAND "${PERL_EXECUTABLE}" "${GENHTML}")
            else()
                set(OO_COVERAGE_TOOLS_AVAILABLE OFF)
                message(STATUS "lcov/genhtml are Perl scripts, but Perl was not found")
            endif()
        endif()

        if(PERL_FOUND)
            get_filename_component(OO_PERL_BIN_DIR "${PERL_EXECUTABLE}" DIRECTORY)
            get_filename_component(OO_MSYS_ROOT "${OO_PERL_BIN_DIR}/../.." ABSOLUTE)
            if(EXISTS "${OO_MSYS_ROOT}/usr/bin")
                cmake_path(CONVERT "${OO_MSYS_ROOT}/usr/bin;${OO_PERL_BIN_DIR};$ENV{PATH}"
                           TO_NATIVE_PATH_LIST OO_COVERAGE_ENV_PATH NORMALIZE)
            endif()
        endif()
    endif()

    if(OO_COVERAGE_TOOLS_AVAILABLE)
        add_custom_target(coverage_reset
            COMMAND ${CMAKE_COMMAND}
                    -DCOVERAGE_BUILD_DIR=${CMAKE_BINARY_DIR}
                    -P ${OO_ROOT}/cmake/ResetCoverageData.cmake
            COMMENT "Remove stale GCC coverage counters before a test run"
            VERBATIM
        )
        add_custom_target(coverage
            COMMAND ${CMAKE_COMMAND} -E env "PATH=${OO_COVERAGE_ENV_PATH}"
                    ${OO_LCOV_COMMAND} --capture --directory ${OO_COVERAGE_CAPTURE_DIR}
                     --output-file coverage.info
                     --rc lcov_branch_coverage=1
                     --gcov-tool ${GCOV}
            COMMAND ${CMAKE_COMMAND} -E env "PATH=${OO_COVERAGE_ENV_PATH}"
                    ${OO_LCOV_COMMAND} --remove coverage.info
                     */tests/* *\\tests\\*
                     */third-party/* *\\third-party\\*
                     */MSYS2/* *\\MSYS2\\*
                     D:/MSYS2/* D:\\MSYS2\\*
                     /usr/*
                     --output-file coverage.info
            COMMAND ${CMAKE_COMMAND} -E env "PATH=${OO_COVERAGE_ENV_PATH}"
                    ${OO_GENHTML_COMMAND} coverage.info
                     --output-directory coverage_report
                     --title "OpenOcean Coverage" --legend
            WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
            COMMENT "生成代码覆盖率报告 → ${CMAKE_BINARY_DIR}/coverage_report/index.html"
        )
        message(STATUS "Coverage reset: cmake --build build --target coverage_reset")
        message(STATUS "覆盖率报告: cmake --build build --target coverage")
    else()
        message(STATUS "lcov/genhtml 未安装 — 覆盖率报告不可用")
    endif()
endif()

# -----------------------------------------------------------------------------
# 安装
# -----------------------------------------------------------------------------
include(GNUInstallDirs)
install(TARGETS openocean_core openocean_cli openocean_app_host openocean_runtime_host openocean_plugin_builder openocean_plugin_installer openocean_apkg_validator
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
install(DIRECTORY include/openocean DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
