cmake_minimum_required(VERSION 3.24)
project(OpenOceanSdkBundleSmoke LANGUAGES CXX)

find_package(OpenOceanSDK CONFIG REQUIRED)

# Runtime scans run in script mode, where compiler auto-detection is unavailable.
if(MSVC)
    set(_expected_scan_tool dumpbin)
else()
    set(_expected_scan_tool objdump)
endif()
if(NOT CMAKE_GET_RUNTIME_DEPENDENCIES_TOOL STREQUAL _expected_scan_tool OR
   NOT EXISTS "${CMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND}")
    message(FATAL_ERROR "SDK runtime scanner does not match the consumer compiler")
endif()
if(WIN32)
    set(_expected_scan_platform "windows+pe")
else()
    set(_expected_scan_platform "linux+elf")
endif()
if(NOT CMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM STREQUAL _expected_scan_platform)
    message(FATAL_ERROR "SDK runtime scanner does not match the consumer binary format")
endif()

set(SMOKE_FACTORY_FUNCTION "openocean::sdk_smoke::build_smoke_plugin"
    CACHE STRING "Factory used to exercise SDK CMake validation")
set(SMOKE_PLUGIN_OUTPUT "${CMAKE_BINARY_DIR}/smoke_plugin.apkg"
    CACHE FILEPATH "APKG output used to exercise SDK CMake validation")

add_library(smoke_model STATIC model.cpp)
target_include_directories(smoke_model PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

openocean_add_cpp_model_plugin(
    TARGET smoke_plugin
    MODEL_TARGET smoke_model
    PLUGIN_HEADER binding.h
    PLUGIN_SOURCES binding.cpp
    FACTORY_FUNCTION "${SMOKE_FACTORY_FUNCTION}"
    OUTPUT "${SMOKE_PLUGIN_OUTPUT}")

foreach(module IN LISTS OO_SDK_MODULES)
    if(NOT TARGET OpenOceanSDK::${module})
        message(FATAL_ERROR "SDK did not export module ${module}")
    endif()
endforeach()
add_executable(module_consumer module_consumer.cpp)
target_link_libraries(module_consumer PRIVATE OpenOceanSDK::foundation)

if(OO_SDK_SANITIZERS)
    add_executable(sanitizer_probe sanitizer_probe.cpp)
    target_link_libraries(sanitizer_probe PRIVATE OpenOceanSDK::foundation)
endif()
