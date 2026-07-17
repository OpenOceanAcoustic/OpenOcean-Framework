cmake_minimum_required(VERSION 3.24)
project(OpenOceanSdkBundleSmoke LANGUAGES CXX)

find_package(OpenOceanSDK CONFIG REQUIRED)

set(SMOKE_FACTORY_FUNCTION "openocean::sdk_smoke::build_smoke_plugin"
    CACHE STRING "Factory used to exercise SDK CMake validation")
set(SMOKE_PLUGIN_OUTPUT "${CMAKE_BINARY_DIR}/smoke_plugin.apkg"
    CACHE FILEPATH "APKG output used to exercise SDK CMake validation")

add_executable(smoke_worker worker.cpp)
openocean_add_plugin(
    TARGET smoke_plugin
    BINDING_HEADER binding.h
    BINDING_SOURCE binding.cpp
    FACTORY_FUNCTION "${SMOKE_FACTORY_FUNCTION}"
    WORKER smoke_worker
    OUTPUT "${SMOKE_PLUGIN_OUTPUT}")
