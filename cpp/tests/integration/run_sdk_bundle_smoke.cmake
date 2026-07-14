file(REMOVE_RECURSE "${BINARY_DIR}")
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
