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

function(oo_apply_compiler_warnings target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE
            /utf-8
            /W4
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
            /wd4100
            /wd4127
            /wd4834
            /wd4996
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
        endif()
    endif()
endfunction()

if(OPENOCEAN_ENABLE_ASAN)
    if(MSVC)
        add_compile_options(/fsanitize=address)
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
        add_link_options(--coverage)
    endif()
endif()
