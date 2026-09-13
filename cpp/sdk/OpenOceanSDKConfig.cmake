include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/OpenOceanRuntimeDependencyTool.cmake")
openocean_select_runtime_dependency_tool()
get_filename_component(_OO_SDK_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
include("${CMAKE_CURRENT_LIST_DIR}/OpenOceanSDKManifest.cmake")
if(NOT CMAKE_SYSTEM_NAME STREQUAL OO_SDK_SYSTEM OR
   NOT CMAKE_CXX_COMPILER_ID STREQUAL OO_SDK_COMPILER OR
   NOT CMAKE_SIZEOF_VOID_P EQUAL OO_SDK_POINTER_SIZE)
    message(FATAL_ERROR "OpenOcean SDK platform/compiler/architecture does not match this consumer")
endif()
if(NOT OO_SDK_BUILD_CONTRACT EQUAL 2 OR
   NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL OO_SDK_FRONTEND OR
   NOT CMAKE_CXX_COMPILER_VERSION VERSION_EQUAL OO_SDK_COMPILER_VERSION)
    message(FATAL_ERROR "OpenOcean SDK compiler version/frontend build contract does not match this consumer")
endif()
if(DEFINED OPENOCEAN_SDK_EXPECT_SANITIZERS AND
   NOT "${OPENOCEAN_SDK_EXPECT_SANITIZERS}" STREQUAL "${OO_SDK_SANITIZERS}")
    message(FATAL_ERROR "OpenOcean SDK sanitizer contract does not match the consumer request")
endif()
set(_sdk_consumer_flags "${CMAKE_CXX_FLAGS};${CMAKE_EXE_LINKER_FLAGS}")
foreach(_configuration IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    string(APPEND _sdk_consumer_flags ";${CMAKE_CXX_FLAGS_${_configuration}};${CMAKE_EXE_LINKER_FLAGS_${_configuration}}")
endforeach()
string(REGEX MATCHALL "[-/]fsanitize=[A-Za-z,]+" _sanitizer_flags "${_sdk_consumer_flags}")
foreach(_flag IN LISTS _sanitizer_flags)
    string(REGEX REPLACE "^[-/]fsanitize=" "" _explicit_sanitizers "${_flag}")
    string(REPLACE "," ";" _explicit_sanitizers "${_explicit_sanitizers}")
    foreach(_sanitizer IN LISTS _explicit_sanitizers)
        if(NOT _sanitizer IN_LIST OO_SDK_SANITIZERS)
            message(FATAL_ERROR "Consumer sanitizer ${_sanitizer} is incompatible with the OpenOcean SDK")
        endif()
    endforeach()
endforeach()
if(_sdk_consumer_flags MATCHES "-fno-sanitize=" AND OO_SDK_SANITIZERS)
    message(FATAL_ERROR "A sanitized OpenOcean SDK cannot disable instrumentation in its consumer")
endif()
if(NOT OO_SDK_GLIBCXX_ABI STREQUAL "none")
    include(CheckCXXSourceCompiles)
    unset(_OO_CONSUMER_GLIBCXX_ABI_MATCH CACHE)
    check_cxx_source_compiles("#include <string>
static_assert(_GLIBCXX_USE_CXX11_ABI == ${OO_SDK_GLIBCXX_ABI});
int main(){}" _OO_CONSUMER_GLIBCXX_ABI_MATCH)
    if(NOT _OO_CONSUMER_GLIBCXX_ABI_MATCH)
        message(FATAL_ERROR "OpenOcean SDK libstdc++ string ABI does not match this consumer")
    endif()
endif()
if(MSVC)
    if(NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL OO_SDK_ARCH)
        message(FATAL_ERROR "MSVC SDK target architecture does not match the consumer")
    endif()
    set(_consumer_configs ${CMAKE_BUILD_TYPE} ${CMAKE_CONFIGURATION_TYPES})
    foreach(_config IN LISTS _consumer_configs)
        if(NOT _config STREQUAL OO_SDK_CONFIGURATION)
            message(FATAL_ERROR "MSVC SDK requires ${OO_SDK_CONFIGURATION}; select matching CMAKE_BUILD_TYPE or CMAKE_CONFIGURATION_TYPES")
        endif()
    endforeach()
    set(_consumer_runtime "${CMAKE_MSVC_RUNTIME_LIBRARY}")
    if(NOT _consumer_runtime OR _consumer_runtime STREQUAL "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
        if(OO_SDK_CONFIGURATION STREQUAL "Debug")
            set(_consumer_runtime MultiThreadedDebugDLL)
        else()
            set(_consumer_runtime MultiThreadedDLL)
        endif()
    endif()
    if(NOT _consumer_runtime STREQUAL OO_SDK_MSVC_RUNTIME)
        message(FATAL_ERROR "MSVC SDK and consumer runtime library settings differ")
    endif()
endif()
function(_oo_import name key)
    set(_file "${_OO_SDK_ROOT}/lib/${OO_SDK_LIBRARY_${key}}")
    if(NOT OO_SDK_LIBRARY_${key} OR NOT EXISTS "${_file}")
        message(FATAL_ERROR "OpenOcean SDK is incomplete: library ${key}")
    endif()
    add_library(OpenOceanSDK::${name} UNKNOWN IMPORTED GLOBAL)
    set_target_properties(OpenOceanSDK::${name} PROPERTIES IMPORTED_LOCATION "${_file}")
endfunction()
_oo_import(YamlCpp yaml-cpp_yaml-cpp)
_oo_import(LibArchive OpenOceanLibArchive)
_oo_import(Mimalloc mimalloc-static)
add_library(OpenOceanSDK::BuildSettings INTERFACE IMPORTED GLOBAL)
set_target_properties(OpenOceanSDK::BuildSettings PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${_OO_SDK_ROOT}/include;${_OO_SDK_ROOT}/third-party/include;${_OO_SDK_ROOT}/third-party/include/eigen;${_OO_SDK_ROOT}/third-party/include/xxhash"
    INTERFACE_COMPILE_FEATURES cxx_std_20
    INTERFACE_COMPILE_DEFINITIONS OPENOCEAN_USE_MIMALLOC
    INTERFACE_LINK_LIBRARIES "OpenOceanSDK::Mimalloc")
if(OO_SDK_SANITIZERS)
    if(MSVC)
        if(NOT "${OO_SDK_SANITIZERS}" STREQUAL "address")
            message(FATAL_ERROR "Unsupported MSVC-compatible SDK sanitizer contract")
        endif()
        set_property(TARGET OpenOceanSDK::BuildSettings APPEND PROPERTY INTERFACE_COMPILE_OPTIONS /fsanitize=address)
        set_property(TARGET OpenOceanSDK::BuildSettings APPEND PROPERTY INTERFACE_LINK_OPTIONS /INCREMENTAL:NO)
        if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            set_property(TARGET OpenOceanSDK::BuildSettings APPEND PROPERTY INTERFACE_LINK_OPTIONS "LINKER:/LIBPATH:${_OO_SDK_ROOT}/lib")
        endif()
    else()
        list(JOIN OO_SDK_SANITIZERS "," _sanitizers)
        set_property(TARGET OpenOceanSDK::BuildSettings APPEND PROPERTY INTERFACE_COMPILE_OPTIONS "-fsanitize=${_sanitizers}" -fno-omit-frame-pointer)
        set_property(TARGET OpenOceanSDK::BuildSettings APPEND PROPERTY INTERFACE_LINK_OPTIONS "-fsanitize=${_sanitizers}")
    endif()
endif()
if(WIN32)
    set_property(TARGET OpenOceanSDK::BuildSettings APPEND PROPERTY INTERFACE_COMPILE_DEFINITIONS NOMINMAX)
    set_property(TARGET OpenOceanSDK::BuildSettings APPEND PROPERTY
        INTERFACE_LINK_LIBRARIES psapi shell32 user32 advapi32 bcrypt)
else()
    find_package(Threads REQUIRED)
    set_property(TARGET OpenOceanSDK::BuildSettings APPEND PROPERTY INTERFACE_LINK_LIBRARIES Threads::Threads ${CMAKE_DL_LIBS})
    # All dependencies reside beside each other; use transitive ELF RPATH, including
    # the worker's own directory so a packaged worker can retain adjacent libraries.
    set_property(TARGET OpenOceanSDK::BuildSettings APPEND PROPERTY INTERFACE_LINK_OPTIONS
        "LINKER:--disable-new-dtags" "LINKER:-rpath,${_OO_SDK_ROOT}/runtime" "LINKER:-rpath,$ORIGIN")
endif()
foreach(_module IN LISTS OO_SDK_MODULES)
    _oo_import(${_module} openocean_${_module})
endforeach()
foreach(_module IN LISTS OO_SDK_MODULES)
    file(READ "${CMAKE_CURRENT_LIST_DIR}/modules/${_module}/module.json" _json)
    string(JSON _count LENGTH "${_json}" dependencies)
    set(_links OpenOceanSDK::BuildSettings)
    if(_count GREATER 0)
        math(EXPR _last "${_count} - 1")
        foreach(_index RANGE 0 ${_last})
            string(JSON _dependency GET "${_json}" dependencies ${_index})
            if(NOT TARGET OpenOceanSDK::${_dependency})
                message(FATAL_ERROR "SDK module ${_module} has an unknown dependency: ${_dependency}")
            endif()
            list(APPEND _links OpenOceanSDK::${_dependency})
        endforeach()
    endif()
    string(JSON _library_count ERROR_VARIABLE _no_libraries LENGTH "${_json}" implementation_libraries)
    if(NOT _no_libraries AND _library_count GREATER 0)
        math(EXPR _library_last "${_library_count} - 1")
        foreach(_index RANGE 0 ${_library_last})
            string(JSON _library GET "${_json}" implementation_libraries ${_index})
            if(_library STREQUAL "yaml-cpp::yaml-cpp")
                list(APPEND _links "$<LINK_ONLY:OpenOceanSDK::YamlCpp>")
            elseif(_library STREQUAL "OpenOceanLibArchive")
                list(APPEND _links "$<LINK_ONLY:OpenOceanSDK::LibArchive>")
            else()
                message(FATAL_ERROR "SDK module ${_module} has an unknown implementation library: ${_library}")
            endif()
        endforeach()
    endif()
    set_property(TARGET OpenOceanSDK::${_module} PROPERTY INTERFACE_LINK_LIBRARIES "${_links}")
endforeach()
# Compatibility aggregator links the exported modules, never a second copy of their objects.
add_library(OpenOceanSDK::Core INTERFACE IMPORTED GLOBAL)
foreach(_module IN LISTS OO_SDK_MODULES)
    set_property(TARGET OpenOceanSDK::Core APPEND PROPERTY INTERFACE_LINK_LIBRARIES OpenOceanSDK::${_module})
endforeach()
set(_OO_SDK_TOOL_PREFIX "${CMAKE_COMMAND}" -E env)
if(UNIX)
    list(APPEND _OO_SDK_TOOL_PREFIX "LD_LIBRARY_PATH=${_OO_SDK_ROOT}/runtime")
endif()

set(OpenOceanSDK_FOUND TRUE)
set(OpenOceanSDK_ROOT "${_OO_SDK_ROOT}")
set(OPENOCEAN_PLUGIN_OUTPUT_ROOT "${CMAKE_BINARY_DIR}" CACHE PATH
    "Root directory for generated OpenOcean APKG files")

function(_openocean_require_path_within root candidate label)
    file(RELATIVE_PATH _relative "${root}" "${candidate}")
    if(IS_ABSOLUTE "${_relative}" OR _relative MATCHES "^\\.\\.([/\\\\]|$)")
        message(FATAL_ERROR "${label} must stay inside ${root}: ${candidate}")
    endif()
endfunction()

function(openocean_add_plugin)
    set(_options)
    set(_one_value
        TARGET BINDING_HEADER BINDING_SOURCE FACTORY_FUNCTION WORKER OUTPUT)
    cmake_parse_arguments(OO_PLUGIN "${_options}" "${_one_value}" "" ${ARGN})
    foreach(_required IN ITEMS
            TARGET BINDING_HEADER BINDING_SOURCE FACTORY_FUNCTION WORKER OUTPUT)
        if(NOT OO_PLUGIN_${_required})
            message(FATAL_ERROR "openocean_add_plugin requires ${_required}")
        endif()
    endforeach()
    if(NOT TARGET ${OO_PLUGIN_WORKER})
        message(FATAL_ERROR "openocean_add_plugin WORKER must name an existing CMake target")
    endif()
    if(UNIX)
        # The caller's worker may link an independent model library without Core.
        # Its installed dependency closure still needs an origin-relative lookup.
        target_link_options(${OO_PLUGIN_WORKER} PRIVATE "LINKER:-rpath,$ORIGIN")
    endif()
    if(NOT OO_PLUGIN_FACTORY_FUNCTION MATCHES
       "^[A-Za-z_][A-Za-z0-9_]*(::[A-Za-z_][A-Za-z0-9_]*)+$")
        message(FATAL_ERROR
            "openocean_add_plugin FACTORY_FUNCTION must be a qualified C++ identifier")
    endif()

    get_filename_component(_binding_header "${OO_PLUGIN_BINDING_HEADER}" ABSOLUTE
                           BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    get_filename_component(_binding_source "${OO_PLUGIN_BINDING_SOURCE}" ABSOLUTE
                           BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    foreach(_binding_file IN ITEMS _binding_header _binding_source)
        if(NOT EXISTS "${${_binding_file}}")
            message(FATAL_ERROR
                "openocean_add_plugin binding file is missing: ${${_binding_file}}")
        endif()
        _openocean_require_path_within(
            "${CMAKE_CURRENT_SOURCE_DIR}" "${${_binding_file}}" "Plugin binding file")
    endforeach()

    file(RELATIVE_PATH OO_BINDING_HEADER_INCLUDE
         "${CMAKE_CURRENT_SOURCE_DIR}" "${_binding_header}")
    string(REPLACE "\\" "/" OO_BINDING_HEADER_INCLUDE
           "${OO_BINDING_HEADER_INCLUDE}")
    set(OO_FACTORY_FUNCTION "${OO_PLUGIN_FACTORY_FUNCTION}")

    set(_exporter_source
        "${CMAKE_CURRENT_BINARY_DIR}/${OO_PLUGIN_TARGET}_spec_exporter.cpp")
    configure_file(
        "${_OO_SDK_ROOT}/cmake/OpenOceanPluginSpecExporter.cpp.in"
        "${_exporter_source}" @ONLY)
    add_executable(${OO_PLUGIN_TARGET}_spec_exporter
        "${_binding_source}" "${_exporter_source}")
    target_include_directories(${OO_PLUGIN_TARGET}_spec_exporter PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(${OO_PLUGIN_TARGET}_spec_exporter PRIVATE OpenOceanSDK::Core)
    file(GLOB _oo_sdk_runtime_dlls "${_OO_SDK_ROOT}/runtime/*.dll" "${_OO_SDK_ROOT}/runtime/*.so*")
    foreach(_runtime_dll IN LISTS _oo_sdk_runtime_dlls)
        add_custom_command(TARGET ${OO_PLUGIN_TARGET}_spec_exporter POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${_runtime_dll}"
                    "$<TARGET_FILE_DIR:${OO_PLUGIN_TARGET}_spec_exporter>"
            VERBATIM)
    endforeach()

    get_filename_component(_output "${OO_PLUGIN_OUTPUT}" ABSOLUTE
                           BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    get_filename_component(_output_root "${OPENOCEAN_PLUGIN_OUTPUT_ROOT}" ABSOLUTE
                           BASE_DIR "${CMAKE_BINARY_DIR}")
    _openocean_require_path_within(
        "${_output_root}" "${_output}" "OpenOcean plugin output")
    get_filename_component(_output_extension "${_output}" LAST_EXT)
    if(NOT _output_extension STREQUAL ".apkg")
        message(FATAL_ERROR "openocean_add_plugin OUTPUT must end with .apkg")
    endif()
    get_filename_component(_output_dir "${_output}" DIRECTORY)
    set(_spec "${CMAKE_CURRENT_BINARY_DIR}/${OO_PLUGIN_TARGET}.package-spec.json")
    set(_builder "${_OO_SDK_ROOT}/tools/openocean_plugin_builder${CMAKE_EXECUTABLE_SUFFIX}")
    if(NOT EXISTS "${_builder}")
        message(FATAL_ERROR "OpenOcean SDK builder is missing: ${_builder}")
    endif()

    add_custom_command(
        OUTPUT "${_spec}"
        COMMAND "${CMAKE_COMMAND}" "-DEXECUTABLE=$<TARGET_FILE:${OO_PLUGIN_WORKER}>"
                "-DOUTPUT=${_spec}.runtime-files.txt" "-DSDK_RUNTIME=${_OO_SDK_ROOT}/runtime"
                "-DCMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM=${CMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM}"
                "-DCMAKE_GET_RUNTIME_DEPENDENCIES_TOOL=${CMAKE_GET_RUNTIME_DEPENDENCIES_TOOL}"
                "-DCMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND=${CMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND}"
                -P "${_OO_SDK_ROOT}/cmake/OpenOceanResolveRuntimeFiles.cmake"
        COMMAND ${OO_PLUGIN_TARGET}_spec_exporter
                "$<TARGET_FILE:${OO_PLUGIN_WORKER}>" "${_spec}" "${_spec}.runtime-files.txt"
        DEPENDS ${OO_PLUGIN_TARGET}_spec_exporter ${OO_PLUGIN_WORKER}
                "${_binding_header}" "${_binding_source}"
        VERBATIM)
    add_custom_command(
        OUTPUT "${_output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_output_dir}"
        COMMAND "${CMAKE_COMMAND}" -E rm -f "${_output}"
        COMMAND ${_OO_SDK_TOOL_PREFIX} "${_builder}" build --spec "${_spec}" --output "${_output}"
        DEPENDS "${_spec}" ${OO_PLUGIN_WORKER}
        VERBATIM)
    add_custom_target(${OO_PLUGIN_TARGET}_apkg ALL DEPENDS "${_output}")
endfunction()

function(openocean_add_cpp_model_plugin)
    set(_options)
    set(_one_value TARGET MODEL_TARGET PLUGIN_HEADER FACTORY_FUNCTION OUTPUT)
    set(_multi_value PLUGIN_SOURCES)
    cmake_parse_arguments(OO_MODEL "${_options}" "${_one_value}"
                          "${_multi_value}" ${ARGN})
    foreach(_required IN ITEMS
            TARGET MODEL_TARGET PLUGIN_HEADER FACTORY_FUNCTION OUTPUT)
        if(NOT OO_MODEL_${_required})
            message(FATAL_ERROR
                "openocean_add_cpp_model_plugin requires ${_required}")
        endif()
    endforeach()
    if(NOT OO_MODEL_PLUGIN_SOURCES)
        message(FATAL_ERROR
            "openocean_add_cpp_model_plugin requires PLUGIN_SOURCES")
    endif()
    if(NOT TARGET ${OO_MODEL_MODEL_TARGET})
        message(FATAL_ERROR
            "openocean_add_cpp_model_plugin MODEL_TARGET must name an existing CMake target")
    endif()
    if(NOT OO_MODEL_FACTORY_FUNCTION MATCHES
       "^[A-Za-z_][A-Za-z0-9_]*(::[A-Za-z_][A-Za-z0-9_]*)+$")
        message(FATAL_ERROR
            "openocean_add_cpp_model_plugin FACTORY_FUNCTION must be a qualified C++ identifier")
    endif()

    get_filename_component(_plugin_header "${OO_MODEL_PLUGIN_HEADER}" ABSOLUTE
                           BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    set(_plugin_sources)
    foreach(_source IN LISTS OO_MODEL_PLUGIN_SOURCES)
        get_filename_component(_source_absolute "${_source}" ABSOLUTE
                               BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        if(NOT EXISTS "${_source_absolute}")
            message(FATAL_ERROR
                "openocean_add_cpp_model_plugin source is missing: ${_source_absolute}")
        endif()
        _openocean_require_path_within(
            "${CMAKE_CURRENT_SOURCE_DIR}" "${_source_absolute}" "Plugin source")
        list(APPEND _plugin_sources "${_source_absolute}")
    endforeach()
    if(NOT EXISTS "${_plugin_header}")
        message(FATAL_ERROR
            "openocean_add_cpp_model_plugin header is missing: ${_plugin_header}")
    endif()
    _openocean_require_path_within(
        "${CMAKE_CURRENT_SOURCE_DIR}" "${_plugin_header}" "Plugin header")
    file(RELATIVE_PATH OO_CPP_MODEL_PLUGIN_HEADER_INCLUDE
         "${CMAKE_CURRENT_SOURCE_DIR}" "${_plugin_header}")
    string(REPLACE "\\" "/" OO_CPP_MODEL_PLUGIN_HEADER_INCLUDE
           "${OO_CPP_MODEL_PLUGIN_HEADER_INCLUDE}")
    set(OO_CPP_MODEL_FACTORY_FUNCTION "${OO_MODEL_FACTORY_FUNCTION}")

    set(_exporter_source
        "${CMAKE_CURRENT_BINARY_DIR}/${OO_MODEL_TARGET}_model_spec_exporter.cpp")
    set(_worker_source
        "${CMAKE_CURRENT_BINARY_DIR}/${OO_MODEL_TARGET}_model_worker_main.cpp")
    configure_file(
        "${_OO_SDK_ROOT}/cmake/OpenOceanCppModelSpecExporter.cpp.in"
        "${_exporter_source}" @ONLY)
    configure_file(
        "${_OO_SDK_ROOT}/cmake/OpenOceanCppModelWorkerMain.cpp.in"
        "${_worker_source}" @ONLY)

    add_executable(${OO_MODEL_TARGET}_spec_exporter
        ${_plugin_sources} "${_exporter_source}")
    add_executable(${OO_MODEL_TARGET}_worker
        ${_plugin_sources} "${_worker_source}")
    foreach(_target IN ITEMS
            ${OO_MODEL_TARGET}_spec_exporter ${OO_MODEL_TARGET}_worker)
        target_include_directories(${_target} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}")
        target_link_libraries(${_target} PRIVATE
            OpenOceanSDK::Core ${OO_MODEL_MODEL_TARGET})
        file(GLOB _oo_sdk_runtime_dlls "${_OO_SDK_ROOT}/runtime/*.dll" "${_OO_SDK_ROOT}/runtime/*.so*")
        foreach(_runtime_dll IN LISTS _oo_sdk_runtime_dlls)
            add_custom_command(TARGET ${_target} POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                        "${_runtime_dll}" "$<TARGET_FILE_DIR:${_target}>"
                VERBATIM)
        endforeach()
    endforeach()

    get_filename_component(_output "${OO_MODEL_OUTPUT}" ABSOLUTE
                           BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    get_filename_component(_output_root "${OPENOCEAN_PLUGIN_OUTPUT_ROOT}" ABSOLUTE
                           BASE_DIR "${CMAKE_BINARY_DIR}")
    _openocean_require_path_within(
        "${_output_root}" "${_output}" "OpenOcean plugin output")
    get_filename_component(_output_extension "${_output}" LAST_EXT)
    if(NOT _output_extension STREQUAL ".apkg")
        message(FATAL_ERROR
            "openocean_add_cpp_model_plugin OUTPUT must end with .apkg")
    endif()
    get_filename_component(_output_dir "${_output}" DIRECTORY)
    set(_spec "${CMAKE_CURRENT_BINARY_DIR}/${OO_MODEL_TARGET}.package-spec.json")
    set(_builder
        "${_OO_SDK_ROOT}/tools/openocean_plugin_builder${CMAKE_EXECUTABLE_SUFFIX}")
    if(NOT EXISTS "${_builder}")
        message(FATAL_ERROR "OpenOcean SDK builder is missing: ${_builder}")
    endif()

    add_custom_command(
        OUTPUT "${_spec}"
        COMMAND "${CMAKE_COMMAND}" "-DEXECUTABLE=$<TARGET_FILE:${OO_MODEL_TARGET}_worker>"
                "-DOUTPUT=${_spec}.runtime-files.txt" "-DSDK_RUNTIME=${_OO_SDK_ROOT}/runtime"
                "-DCMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM=${CMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM}"
                "-DCMAKE_GET_RUNTIME_DEPENDENCIES_TOOL=${CMAKE_GET_RUNTIME_DEPENDENCIES_TOOL}"
                "-DCMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND=${CMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND}"
                -P "${_OO_SDK_ROOT}/cmake/OpenOceanResolveRuntimeFiles.cmake"
        COMMAND ${OO_MODEL_TARGET}_spec_exporter
                "$<TARGET_FILE:${OO_MODEL_TARGET}_worker>" "${_spec}" "${_spec}.runtime-files.txt"
        DEPENDS ${OO_MODEL_TARGET}_spec_exporter ${OO_MODEL_TARGET}_worker
                "${_plugin_header}" ${_plugin_sources}
        VERBATIM)
    add_custom_command(
        OUTPUT "${_output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_output_dir}"
        COMMAND "${CMAKE_COMMAND}" -E rm -f "${_output}"
        COMMAND ${_OO_SDK_TOOL_PREFIX} "${_builder}" build --spec "${_spec}" --output "${_output}"
        DEPENDS "${_spec}" ${OO_MODEL_TARGET}_worker
        VERBATIM)
    add_custom_target(${OO_MODEL_TARGET}_apkg ALL DEPENDS "${_output}")
endfunction()
