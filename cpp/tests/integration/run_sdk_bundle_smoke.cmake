file(REMOVE_RECURSE "${BINARY_DIR}")
foreach(required IN ITEMS
        "lib/libopenocean_core.a"
        "lib/libyaml-cpp.dll.a"
        "lib/libarchive.dll.a"
        "runtime/libyaml-cpp.dll"
        "runtime/libarchive-13.dll"
        "runtime/libgcc_s_seh-1.dll"
        "runtime/libstdc++-6.dll"
        "runtime/libwinpthread-1.dll")
    if(NOT EXISTS "${SDK_DIR}/${required}")
        message(FATAL_ERROR "self-contained SDK dependency is missing: ${required}")
    endif()
endforeach()
file(GLOB mimalloc_libraries "${SDK_DIR}/lib/libmimalloc*.a")
list(LENGTH mimalloc_libraries mimalloc_count)
if(NOT mimalloc_count EQUAL 1)
    message(FATAL_ERROR "self-contained SDK must contain exactly one mimalloc library")
endif()
file(READ "${SDK_DIR}/cmake/OpenOceanSDKConfig.cmake" sdk_config)
if(sdk_config MATCHES "find_package\\(yaml-cpp" OR
   sdk_config MATCHES "_OO_TOOLCHAIN_PREFIX")
    message(FATAL_ERROR "SDK config must resolve dependencies from the SDK root")
endif()
execute_process(
    COMMAND "${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${BINARY_DIR}"
            -G Ninja
            "-DOpenOceanSDK_DIR=${SDK_DIR}/cmake"
            "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}"
    RESULT_VARIABLE configure_result)
if(NOT configure_result EQUAL 0)
    message(FATAL_ERROR "external SDK fixture configure failed")
endif()
execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${BINARY_DIR}" --target smoke_plugin_apkg
    RESULT_VARIABLE build_result)
if(NOT build_result EQUAL 0)
    message(FATAL_ERROR "external SDK fixture build failed")
endif()
if(NOT EXISTS "${BINARY_DIR}/smoke_plugin.apkg")
    message(FATAL_ERROR "SDK CMake helper did not generate compressed APKG")
endif()
