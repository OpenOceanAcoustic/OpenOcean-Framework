include("${CMAKE_CURRENT_LIST_DIR}/OpenOceanRuntimeDependencyTool.cmake")
openocean_select_runtime_dependency_tool()
if(CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Windows)$")
    message(FATAL_ERROR "SDK runtime dependency staging requires a native Linux or Windows build")
endif()
# Generate a relative-path inventory from the same manifests that drive the build.
get_property(_sdk_modules GLOBAL PROPERTY OPENOCEAN_MODULE_TARGETS)
set(_sdk_libraries ${_sdk_modules} mimalloc-static yaml-cpp::yaml-cpp OpenOceanLibArchive)
set(_sdk_inputs "set(SDK_ROOT [==[${OO_SDK_BUNDLE_DIR}]==])\nset(SDK_SOURCE [==[${OO_ROOT}]==])\nset(SDK_GENERATED [==[${CMAKE_BINARY_DIR}/generated]==])\n")
set(_sdk_msvc_runtime "${CMAKE_MSVC_RUNTIME_LIBRARY}")
if(MSVC AND NOT _sdk_msvc_runtime)
    set(_sdk_msvc_runtime "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()
set(_sdk_manifest "set(OO_SDK_SYSTEM ${CMAKE_SYSTEM_NAME})\nset(OO_SDK_COMPILER ${CMAKE_CXX_COMPILER_ID})\nset(OO_SDK_COMPILER_VERSION ${CMAKE_CXX_COMPILER_VERSION})\nset(OO_SDK_POINTER_SIZE ${CMAKE_SIZEOF_VOID_P})\nset(OO_SDK_ARCH [==[${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}]==])\nset(OO_SDK_CONFIGURATION $<CONFIG>)\nset(OO_SDK_MSVC_RUNTIME [==[${_sdk_msvc_runtime}]==])\n")
set(_sdk_sanitizers)
foreach(_kind IN ITEMS ASAN UBSAN TSAN)
    if(OPENOCEAN_ENABLE_${_kind})
        if(_kind STREQUAL "ASAN")
            list(APPEND _sdk_sanitizers address)
        elseif(_kind STREQUAL "UBSAN")
            list(APPEND _sdk_sanitizers undefined)
        else()
            list(APPEND _sdk_sanitizers thread)
        endif()
    endif()
endforeach()
include(CheckCXXSourceCompiles)
unset(OO_SDK_HAS_GLIBCXX_ABI CACHE)
unset(OO_SDK_GLIBCXX_ABI_ONE CACHE)
check_cxx_source_compiles("#include <string>
#ifndef _GLIBCXX_USE_CXX11_ABI
#error not libstdc++
#endif
int main(){}" OO_SDK_HAS_GLIBCXX_ABI)
set(_sdk_glibcxx_abi "none")
if(OO_SDK_HAS_GLIBCXX_ABI)
    check_cxx_source_compiles("#include <string>
static_assert(_GLIBCXX_USE_CXX11_ABI == 1);
int main(){}" OO_SDK_GLIBCXX_ABI_ONE)
    if(OO_SDK_GLIBCXX_ABI_ONE)
        set(_sdk_glibcxx_abi 1)
    else()
        set(_sdk_glibcxx_abi 0)
    endif()
endif()
string(APPEND _sdk_manifest "set(OO_SDK_BUILD_CONTRACT 2)\nset(OO_SDK_FRONTEND [==[${CMAKE_CXX_COMPILER_FRONTEND_VARIANT}]==])\nset(OO_SDK_GLIBCXX_ABI ${_sdk_glibcxx_abi})\nset(OO_SDK_SANITIZERS [==[${_sdk_sanitizers}]==])\n")
# clang-cl object auto-link directives name compiler-rt libraries. Ship those
# libraries as well as the DLL discovered from native executables.
if(OPENOCEAN_SANITIZER_RUNTIME_DIR)
    file(GLOB _sdk_asan_libraries "${OPENOCEAN_SANITIZER_RUNTIME_DIR}/clang_rt.asan*.lib")
    if(NOT _sdk_asan_libraries)
        message(FATAL_ERROR "clang-cl ASAN import/thunk libraries are missing")
    endif()
    foreach(_library IN LISTS _sdk_asan_libraries)
        string(APPEND _sdk_inputs "list(APPEND SDK_LIBRARIES [==[${_library}]==])\n")
    endforeach()
endif()
foreach(_target IN LISTS _sdk_libraries)
    string(REPLACE "::" "_" _key "${_target}")
    string(APPEND _sdk_inputs "list(APPEND SDK_LIBRARIES [==[$<TARGET_LINKER_FILE:${_target}>]==])\n")
    string(APPEND _sdk_manifest "set(OO_SDK_LIBRARY_${_key} [==[$<TARGET_LINKER_FILE_NAME:${_target}>]==])\n")
endforeach()
foreach(_target IN LISTS _sdk_modules)
    string(REGEX REPLACE "^openocean_" "" _module "${_target}")
    string(APPEND _sdk_manifest "list(APPEND OO_SDK_MODULES ${_module})\n")
endforeach()
foreach(_target IN ITEMS openocean_plugin_builder openocean_plugin_installer openocean_apkg_validator)
    string(APPEND _sdk_inputs "list(APPEND SDK_TOOLS [==[$<TARGET_FILE:${_target}>]==])\n")
endforeach()
string(APPEND _sdk_inputs "set(SDK_RUNTIME_SEARCH [==[${OO_TOOLCHAIN_PREFIX}/bin;${OPENOCEAN_SANITIZER_RUNTIME_DIR};$<TARGET_FILE_DIR:yaml-cpp::yaml-cpp>]==])\nset(SDK_YAML_INCLUDES [==[$<TARGET_PROPERTY:yaml-cpp::yaml-cpp,INTERFACE_INCLUDE_DIRECTORIES>]==])\nset(CMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM ${CMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM})\nset(CMAKE_GET_RUNTIME_DEPENDENCIES_TOOL ${CMAKE_GET_RUNTIME_DEPENDENCIES_TOOL})\nset(CMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND [==[${CMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND}]==])\n")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/sdk-inputs-$<CONFIG>.cmake" CONTENT "${_sdk_inputs}")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/sdk-manifest-$<CONFIG>.cmake" CONTENT "${_sdk_manifest}")
add_custom_target(openocean_sdk_bundle ALL
    COMMAND "${CMAKE_COMMAND}"
        "-DINPUTS=${CMAKE_BINARY_DIR}/sdk-inputs-$<CONFIG>.cmake"
        "-DMANIFEST=${CMAKE_BINARY_DIR}/sdk-manifest-$<CONFIG>.cmake"
        -P "${CMAKE_SOURCE_DIR}/cmake/OpenOceanStageSdkDependencies.cmake"
    DEPENDS ${_sdk_modules} mimalloc-static
        openocean_plugin_builder openocean_plugin_installer openocean_apkg_validator
    COMMENT "Stage native standalone SDK with module and runtime dependency closure"
    VERBATIM)
