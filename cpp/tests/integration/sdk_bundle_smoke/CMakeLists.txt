cmake_minimum_required(VERSION 3.24)
project(OpenOceanSdkBundleSmoke LANGUAGES CXX)

find_package(OpenOceanSDK CONFIG REQUIRED)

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
