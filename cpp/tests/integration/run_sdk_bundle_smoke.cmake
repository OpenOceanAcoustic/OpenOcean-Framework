# Copy both consumer sources and SDK before configuring: no source-tree include or
# package config lookup is permitted for this independent consumer.
file(REMOVE_RECURSE "${BINARY_DIR}" "${BINARY_DIR}-sdk" "${BINARY_DIR}-source")
file(COPY "${SDK_DIR}/" DESTINATION "${BINARY_DIR}-sdk")
file(COPY "${SOURCE_DIR}/" DESTINATION "${BINARY_DIR}-source")
set(SDK_DIR "${BINARY_DIR}-sdk")
set(SOURCE_DIR "${BINARY_DIR}-source")
if(NOT BUILD_CONFIG)
    set(BUILD_CONFIG Debug)
endif()
foreach(mismatch IN ITEMS OFF ON)
    execute_process(
        COMMAND "${CMAKE_COMMAND}"
            "-DHELPER=${SDK_DIR}/cmake/OpenOceanRuntimeDependencyTool.cmake"
            "-DTEST_ROOT=${BINARY_DIR}-conflicts"
            "-DMISMATCH=${mismatch}"
            -P "${SOURCE_DIR}/runtime_conflict_probe.cmake"
        RESULT_VARIABLE conflict_result
        OUTPUT_VARIABLE conflict_output
        ERROR_VARIABLE conflict_error)
    if(mismatch)
        if(conflict_result EQUAL 0 OR NOT conflict_error MATCHES "Runtime dependency SHA256 conflict")
            message(FATAL_ERROR "SDK accepted differing runtime copies: ${conflict_output} ${conflict_error}")
        endif()
    elseif(NOT conflict_result EQUAL 0)
        message(FATAL_ERROR "SDK rejected identical runtime copies: ${conflict_output} ${conflict_error}")
    endif()
endforeach()
file(REMOVE_RECURSE "${BINARY_DIR}-conflicts")
include("${SDK_DIR}/cmake/OpenOceanSDKManifest.cmake")
foreach(module IN LISTS OO_SDK_MODULES)
    if(NOT EXISTS "${SDK_DIR}/lib/${OO_SDK_LIBRARY_openocean_${module}}")
        message(FATAL_ERROR "SDK module library missing: ${module}")
    endif()
endforeach()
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
            "-DCMAKE_BUILD_TYPE=${BUILD_CONFIG}"
            "-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF"
            "-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF"
    RESULT_VARIABLE configure_result)
if(NOT configure_result EQUAL 0)
    message(FATAL_ERROR "external SDK fixture configure failed")
endif()
execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${BINARY_DIR}" --config "${BUILD_CONFIG}" --parallel 3
    RESULT_VARIABLE build_result)
if(NOT build_result EQUAL 0)
    message(FATAL_ERROR "external SDK fixture build failed")
endif()
execute_process(COMMAND "${BINARY_DIR}/module_consumer${CMAKE_EXECUTABLE_SUFFIX}"
    RESULT_VARIABLE module_result)
if(NOT module_result EQUAL 0)
    message(FATAL_ERROR "Independent Foundation module consumer failed")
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
            "-DCMAKE_BUILD_TYPE=${BUILD_CONFIG}"
            "-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF"
            "-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF"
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
            "-DCMAKE_BUILD_TYPE=${BUILD_CONFIG}"
            "-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF"
            "-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF"
            "-DOPENOCEAN_PLUGIN_OUTPUT_ROOT=${escaped_output_binary_dir}"
            "-DSMOKE_PLUGIN_OUTPUT=${escaped_output}"
    RESULT_VARIABLE escaped_output_result
    OUTPUT_QUIET
    ERROR_QUIET)
if(escaped_output_result EQUAL 0)
    message(FATAL_ERROR "SDK CMake helper accepted an APKG output path escape")
endif()

# Negative dependency-lock cases go through the actual published builder.
file(READ "${BINARY_DIR}/smoke_plugin.package-spec.json" valid_spec)
foreach(case IN ITEMS digest traversal duplicate missing unknown_digest no_entrypoint too_many)
    set(spec "${valid_spec}")
    if(case STREQUAL "digest")
        string(JSON spec SET "${spec}" execution runtime_files 0 digest "\"xxh256:0000000000000000000000000000000000000000000000000000000000000000\"")
    elseif(case STREQUAL "traversal")
        string(JSON spec SET "${spec}" execution runtime_files 0 relative_path "\"runtime/../../escape\"")
    elseif(case STREQUAL "duplicate")
        string(JSON first GET "${spec}" execution runtime_files 0)
        string(JSON spec SET "${spec}" execution runtime_files 1 "${first}")
    elseif(case STREQUAL "unknown_digest")
        string(JSON spec SET "${spec}" execution runtime_files 0 digest "\"sha256:0000000000000000000000000000000000000000000000000000000000000000\"")
    elseif(case STREQUAL "no_entrypoint")
        string(JSON spec SET "${spec}" execution entrypoint "\"runtime/not-declared\"")
    elseif(case STREQUAL "too_many")
        string(JSON first GET "${spec}" execution runtime_files 0)
        foreach(index RANGE 0 256)
            string(JSON spec SET "${spec}" execution runtime_files ${index} "${first}")
        endforeach()
    else()
        string(JSON spec SET "${spec}" execution runtime_files 0 source_path "\"missing-runtime-library\"")
    endif()
    file(WRITE "${BINARY_DIR}/${case}.json" "${spec}")
    execute_process(COMMAND "${SDK_DIR}/tools/openocean_plugin_builder${worker_suffix}" build
        --spec "${BINARY_DIR}/${case}.json" --output "${BINARY_DIR}/${case}.apkg"
        RESULT_VARIABLE invalid_result OUTPUT_QUIET ERROR_QUIET)
    if(invalid_result EQUAL 0 OR EXISTS "${BINARY_DIR}/${case}.apkg")
        message(FATAL_ERROR "Builder accepted invalid runtime dependency lock: ${case}")
    endif()
endforeach()
file(REMOVE_RECURSE "${BINARY_DIR}-installed")
execute_process(COMMAND "${SDK_DIR}/tools/openocean_plugin_installer${worker_suffix}" install
    "${BINARY_DIR}/smoke_plugin.apkg" --store "${BINARY_DIR}-installed"
    RESULT_VARIABLE install_result OUTPUT_VARIABLE install_output ERROR_VARIABLE install_error)
if(NOT install_result EQUAL 0)
    message(FATAL_ERROR "Standalone SDK APKG installation failed: ${install_error}")
endif()
string(REGEX MATCH "root=([^\r\n]+)" root_match "${install_output}")
set(installed_root "${CMAKE_MATCH_1}")
file(READ "${installed_root}/package-spec.json" installed_spec)
string(JSON installed_entrypoint GET "${installed_spec}" execution entrypoint)
if(installed_spec MATCHES "${BINARY_DIR}" OR installed_spec MATCHES "${SDK_DIR}")
    message(FATAL_ERROR "Installed package leaks build-time source paths")
endif()
# Hide the complete SDK and original worker output before executing the installed
# artifact: ELF/DLL lookup must be satisfied by the package plus the base OS.
file(RENAME "${SDK_DIR}" "${SDK_DIR}-offline")
file(RENAME "${BINARY_DIR}" "${BINARY_DIR}-offline")
execute_process(COMMAND "${installed_root}/${installed_entrypoint}"
    INPUT_FILE "${BINARY_DIR}-offline/worker-input.ndjson"
    RESULT_VARIABLE installed_result OUTPUT_VARIABLE installed_output ERROR_VARIABLE installed_error)
file(RENAME "${BINARY_DIR}-offline" "${BINARY_DIR}")
file(RENAME "${SDK_DIR}-offline" "${SDK_DIR}")
if(NOT installed_result EQUAL 0 OR NOT installed_output MATCHES "\\\"result\\\":42")
    message(FATAL_ERROR "Installed worker requires its removed SDK/build environment: ${installed_error} ${installed_output}")
endif()

# The independent caller obtains instrumentation through the imported module.
# Normal execution must work; deliberately invalid operations must be detected.
if(OO_SDK_SANITIZERS)
    execute_process(COMMAND "${BINARY_DIR}/sanitizer_probe${worker_suffix}"
        RESULT_VARIABLE probe_result ERROR_VARIABLE probe_error TIMEOUT 30)
    if(NOT probe_result EQUAL 0)
        message(FATAL_ERROR "Sanitized SDK consumer normal execution failed: ${probe_error}")
    endif()
    foreach(sanitizer IN LISTS OO_SDK_SANITIZERS)
        if(sanitizer STREQUAL "address" OR sanitizer STREQUAL "undefined")
            execute_process(COMMAND "${CMAKE_COMMAND}" -E env "UBSAN_OPTIONS=halt_on_error=1"
                "${BINARY_DIR}/sanitizer_probe${worker_suffix}" "${sanitizer}"
                RESULT_VARIABLE invalid_result ERROR_VARIABLE invalid_error TIMEOUT 30)
            file(WRITE "${BINARY_DIR}/sanitizer-${sanitizer}.stderr.txt" "${invalid_error}")
            if(invalid_result EQUAL 0 OR NOT invalid_error MATCHES "AddressSanitizer|runtime error:")
                message(FATAL_ERROR "Imported SDK did not instrument ${sanitizer} consumer: ${invalid_error}")
            endif()
            message(STATUS "SDK ${sanitizer} instrumentation rejected the controlled invalid operation")
        endif()
    endforeach()
endif()

foreach(contract_case IN ITEMS sanitizer frontend compiler string_abi)
    set(extra_flags)
    if(contract_case STREQUAL "sanitizer")
        list(APPEND extra_flags "-DOPENOCEAN_SDK_EXPECT_SANITIZERS=incompatible")
        set(expected_message "sanitizer contract")
    elseif(contract_case STREQUAL "string_abi")
        if(OO_SDK_GLIBCXX_ABI STREQUAL "none")
            continue()
        endif()
        math(EXPR opposite_abi "1 - ${OO_SDK_GLIBCXX_ABI}")
        list(APPEND extra_flags "-DCMAKE_CXX_FLAGS=-D_GLIBCXX_USE_CXX11_ABI=${opposite_abi}")
        set(expected_message "string ABI")
    else()
        file(READ "${SDK_DIR}/cmake/OpenOceanSDKManifest.cmake" manifest_before)
        if(contract_case STREQUAL "frontend")
            file(APPEND "${SDK_DIR}/cmake/OpenOceanSDKManifest.cmake" "\nset(OO_SDK_FRONTEND incompatible)\n")
        else()
            file(APPEND "${SDK_DIR}/cmake/OpenOceanSDKManifest.cmake" "\nset(OO_SDK_COMPILER_VERSION 0.0.0)\n")
        endif()
        set(expected_message "compiler version/frontend")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${BINARY_DIR}-bad-${contract_case}"
        -G Ninja "-DOpenOceanSDK_DIR=${SDK_DIR}/cmake" "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}"
        "-DCMAKE_BUILD_TYPE=${BUILD_CONFIG}" ${extra_flags}
        RESULT_VARIABLE bad_contract_result OUTPUT_QUIET ERROR_VARIABLE bad_contract_error)
    if(contract_case STREQUAL "frontend" OR contract_case STREQUAL "compiler")
        file(WRITE "${SDK_DIR}/cmake/OpenOceanSDKManifest.cmake" "${manifest_before}")
    endif()
    if(bad_contract_result EQUAL 0 OR NOT bad_contract_error MATCHES "${expected_message}")
        message(FATAL_ERROR "Incompatible ${contract_case} SDK was not rejected: ${bad_contract_error}")
    endif()
endforeach()

# Removing one module must fail during package import, before compilation.
file(REMOVE "${SDK_DIR}/lib/${OO_SDK_LIBRARY_openocean_compiler}")
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${BINARY_DIR}-missing-module"
    -G Ninja "-DOpenOceanSDK_DIR=${SDK_DIR}/cmake" "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}"
    "-DCMAKE_BUILD_TYPE=${BUILD_CONFIG}"
    RESULT_VARIABLE missing_result OUTPUT_QUIET ERROR_VARIABLE missing_error)
if(missing_result EQUAL 0 OR NOT missing_error MATCHES "library openocean_compiler")
    message(FATAL_ERROR "Incomplete SDK was not rejected with an actionable module diagnostic")
endif()
