cmake_minimum_required(VERSION 3.24)
project(OpenOceanSdkBundleSmoke LANGUAGES CXX)

find_package(OpenOceanSDK CONFIG REQUIRED)

add_executable(smoke_worker worker.cpp)
openocean_add_plugin(
    TARGET smoke_plugin
    BINDING binding.cpp
    WORKER smoke_worker
    OUTPUT "${CMAKE_BINARY_DIR}/smoke_plugin.apkg")
