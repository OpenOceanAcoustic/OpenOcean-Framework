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
file(GLOB_RECURSE first_party_sdk_sources
    "${SDK_DIR}/include/openocean/*"
    "${SDK_DIR}/cmake/*")
foreach(first_party_sdk_source IN LISTS first_party_sdk_sources)
    if(IS_DIRECTORY "${first_party_sdk_source}")
        continue()
    endif()
    file(READ "${first_party_sdk_source}" first_party_sdk_content)
    if(first_party_sdk_content MATCHES "(^|\\n)[ \\t]*#[ \\t]*define([ \\t]|$)")
        message(FATAL_ERROR
            "OpenOcean first-party SDK source defines a macro: ${first_party_sdk_source}")
    endif()
endforeach()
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
set(worker_suffix "")
if(WIN32)
    set(worker_suffix ".exe")
endif()
set(smoke_worker "${BINARY_DIR}/smoke_plugin_worker${worker_suffix}")
if(NOT EXISTS "${smoke_worker}")
    message(FATAL_ERROR "SDK CMake helper did not generate the model worker")
endif()
set(worker_input "${BINARY_DIR}/worker-input.ndjson")
file(WRITE "${worker_input}"
    "{\"protocol\":\"openocean.process_worker.v3\",\"kind\":\"health\",\"request_id\":\"sdk-health\",\"worker_id\":\"worker-1\",\"payload\":{}}\n"
    "{\"protocol\":\"openocean.process_worker.v3\",\"kind\":\"reset\",\"request_id\":\"sdk-reset\",\"worker_id\":\"worker-1\",\"payload\":{}}\n"
    "{\"protocol\":\"openocean.process_worker.v3\",\"kind\":\"run\",\"request_id\":\"sdk-smoke:sum\",\"run_id\":\"sdk-smoke\",\"worker_id\":\"worker-1\",\"node_id\":\"sum\",\"payload\":{\"lhs\":20,\"rhs\":22}}\n"
    "{\"protocol\":\"openocean.process_worker.v3\",\"kind\":\"shutdown\",\"request_id\":\"sdk-stop\",\"worker_id\":\"worker-1\",\"payload\":{}}\n")
execute_process(
    COMMAND "${smoke_worker}"
    INPUT_FILE "${worker_input}"
    OUTPUT_VARIABLE worker_output
    ERROR_VARIABLE worker_error
    RESULT_VARIABLE worker_result)
if(NOT worker_result EQUAL 0 OR
   NOT worker_output MATCHES "\\\"kind\\\":\\\"health\\\"" OR
   NOT worker_output MATCHES "\\\"kind\\\":\\\"reset\\\"" OR
   NOT worker_output MATCHES "\\\"result\\\":42" OR
   NOT worker_output MATCHES "openocean.payload_envelope")
    message(FATAL_ERROR
        "SDK generated model worker failed: ${worker_error}\n${worker_output}")
endif()
set(invalid_worker_input "${BINARY_DIR}/worker-invalid-input.ndjson")
file(WRITE "${invalid_worker_input}"
    "{\"protocol\":\"openocean.process_worker.v3\",\"kind\":\"run\",\"request_id\":\"sdk-invalid:sum\",\"run_id\":\"sdk-invalid\",\"worker_id\":\"worker-2\",\"node_id\":\"sum\",\"payload\":{\"lhs\":20}}\n"
    "{\"protocol\":\"openocean.process_worker.v3\",\"kind\":\"shutdown\",\"request_id\":\"sdk-invalid-stop\",\"worker_id\":\"worker-2\",\"payload\":{}}\n")
execute_process(
    COMMAND "${smoke_worker}"
    INPUT_FILE "${invalid_worker_input}"
    OUTPUT_VARIABLE invalid_worker_output
    ERROR_VARIABLE invalid_worker_error
    RESULT_VARIABLE invalid_worker_result)
if(NOT invalid_worker_result EQUAL 0 OR
   NOT invalid_worker_output MATCHES "\\\"ok\\\":false" OR
   NOT invalid_worker_output MATCHES "rhs")
    message(FATAL_ERROR
        "SDK generated model worker accepted an invalid payload: ${invalid_worker_error}\n${invalid_worker_output}")
endif()

set(invalid_factory_binary_dir "${BINARY_DIR}-invalid-factory")
file(REMOVE_RECURSE "${invalid_factory_binary_dir}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${invalid_factory_binary_dir}"
            -G Ninja
            "-DOpenOceanSDK_DIR=${SDK_DIR}/cmake"
            "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}"
            "-DSMOKE_FACTORY_FUNCTION=not-qualified"
    RESULT_VARIABLE invalid_factory_result
    OUTPUT_QUIET
    ERROR_QUIET)
if(invalid_factory_result EQUAL 0)
    message(FATAL_ERROR "SDK CMake helper accepted an invalid factory identifier")
endif()

set(escaped_output_binary_dir "${BINARY_DIR}-escaped-output")
file(REMOVE_RECURSE "${escaped_output_binary_dir}")
get_filename_component(escaped_output
    "${escaped_output_binary_dir}/../escaped.apkg" ABSOLUTE)
execute_process(
    COMMAND "${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${escaped_output_binary_dir}"
            -G Ninja
            "-DOpenOceanSDK_DIR=${SDK_DIR}/cmake"
            "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}"
            "-DOPENOCEAN_PLUGIN_OUTPUT_ROOT=${escaped_output_binary_dir}"
            "-DSMOKE_PLUGIN_OUTPUT=${escaped_output}"
    RESULT_VARIABLE escaped_output_result
    OUTPUT_QUIET
    ERROR_QUIET)
if(escaped_output_result EQUAL 0)
    message(FATAL_ERROR "SDK CMake helper accepted an APKG output path escape")
endif()
