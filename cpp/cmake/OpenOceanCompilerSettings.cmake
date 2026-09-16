set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    message(STATUS "Compiler: MSVC ${MSVC_VERSION}")
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(STATUS "Compiler: Clang ${CMAKE_CXX_COMPILER_VERSION}")
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
    message(STATUS "Compiler: GCC ${CMAKE_CXX_COMPILER_VERSION}")
endif()

# Dependencies such as mimalloc enable C after the root C++ project. CMake's
# fallback can select clang.exe for a clang-cl C++ build while retaining MSVC
# flags. Keep driver families aligned unless the caller selected C explicitly.
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC"
   AND NOT CMAKE_C_COMPILER AND "$ENV{CC}" STREQUAL "")
    set(CMAKE_C_COMPILER "${CMAKE_CXX_COMPILER}" CACHE FILEPATH "C compiler matching the selected MSVC driver")
endif()

if(OPENOCEAN_ENABLE_ASAN AND OPENOCEAN_ENABLE_TSAN)
    message(FATAL_ERROR "AddressSanitizer and ThreadSanitizer cannot be combined")
endif()
if(MSVC AND (OPENOCEAN_ENABLE_UBSAN OR OPENOCEAN_ENABLE_TSAN))
    message(FATAL_ERROR "This MSVC-compatible configuration only supports AddressSanitizer")
endif()
if(MSVC AND OPENOCEAN_ENABLE_ASAN AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -print-resource-dir
        RESULT_VARIABLE _asan_resource_result OUTPUT_VARIABLE _asan_resource ERROR_VARIABLE _asan_resource_error
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT _asan_resource_result EQUAL 0 OR NOT IS_DIRECTORY "${_asan_resource}/lib/windows")
        message(FATAL_ERROR "Cannot find clang-cl sanitizer runtime: ${_asan_resource_error}")
    endif()
    set(OPENOCEAN_SANITIZER_RUNTIME_DIR "${_asan_resource}/lib/windows")
    add_link_options("/LIBPATH:${OPENOCEAN_SANITIZER_RUNTIME_DIR}")
endif()

function(oo_apply_compiler_warnings target_name)
    if(WIN32)
        target_compile_definitions(${target_name} PUBLIC NOMINMAX)
        get_target_property(_target_type ${target_name} TYPE)
        if(OPENOCEAN_SANITIZER_RUNTIME_DIR AND _target_type STREQUAL "EXECUTABLE")
            file(GLOB _asan_dlls "${OPENOCEAN_SANITIZER_RUNTIME_DIR}/clang_rt.asan*.dll")
            if(NOT _asan_dlls)
                message(FATAL_ERROR "clang-cl ASAN runtime DLL is missing")
            endif()
            foreach(_dll IN LISTS _asan_dlls)
                add_custom_command(TARGET ${target_name} POST_BUILD
                    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_dll}" "$<TARGET_FILE_DIR:${target_name}>"
                    VERBATIM)
            endforeach()
        endif()
    endif()
    if(MSVC)
        target_compile_options(${target_name} PRIVATE
            /utf-8
            /W4
            /permissive-
            /Zc:__cplusplus
            /wd4100
            /wd4127
            /wd4834
            /wd4996
        )
        # clang-cl already uses its conforming preprocessor and rejects this
        # cl-only compatibility switch as unused under /WX.
        if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
            target_compile_options(${target_name} PRIVATE /Zc:preprocessor)
        endif()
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
            -Wdouble-promotion
            -Wformat=2
        )
        if(MINGW)
            target_compile_options(${target_name} PRIVATE -Wno-null-dereference)
        else()
            target_compile_options(${target_name} PRIVATE -Wnull-dereference)
        endif()
        if(OPENOCEAN_WERROR)
            target_compile_options(${target_name} PRIVATE -Werror)
            # GCC 15 reports optimizer-only false positives while inlining
            # nlohmann/json and std::variant. Keep those diagnostics visible
            # without preventing an optimized product build.
            if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU"
               AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 15)
                target_compile_options(${target_name} PRIVATE
                    -Wno-error=null-dereference
                    -Wno-error=free-nonheap-object
                )
            endif()
        endif()
    endif()
endfunction()

if(OPENOCEAN_ENABLE_ASAN)
    if(MSVC)
        add_compile_options(/fsanitize=address)
        add_link_options(/INCREMENTAL:NO)
    else()
        add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address)
    endif()
endif()

if(OPENOCEAN_ENABLE_UBSAN)
    if(NOT MSVC)
        add_compile_options(-fsanitize=undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=undefined)
    endif()
endif()

if(OPENOCEAN_ENABLE_TSAN)
    if(NOT MSVC)
        add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
        add_link_options(-fsanitize=thread)
    endif()
endif()

if(OPENOCEAN_ENABLE_COVERAGE)
    if(NOT MSVC)
        add_compile_options(--coverage -fprofile-arcs -ftest-coverage)
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            # Runtime workers update shared gcov counters concurrently. Lost updates
            # can produce impossible negative branch counts during lcov capture.
            add_compile_options(-fprofile-update=atomic)
        endif()
        add_link_options(--coverage)
    endif()
endif()
