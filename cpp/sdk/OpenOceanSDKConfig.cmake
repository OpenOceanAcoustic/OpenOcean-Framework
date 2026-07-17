include_guard(GLOBAL)

get_filename_component(_OO_SDK_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

foreach(_required IN ITEMS
        "lib/libopenocean_core.a"
        "lib/libyaml-cpp.dll.a"
        "lib/libarchive.dll.a"
        "runtime/libyaml-cpp.dll"
        "runtime/libarchive-13.dll")
    if(NOT EXISTS "${_OO_SDK_ROOT}/${_required}")
        message(FATAL_ERROR "OpenOcean SDK is incomplete: ${_required}")
    endif()
endforeach()
file(GLOB _OO_MIMALLOC_LIBRARIES "${_OO_SDK_ROOT}/lib/libmimalloc*.a")
list(LENGTH _OO_MIMALLOC_LIBRARIES _OO_MIMALLOC_COUNT)
if(NOT _OO_MIMALLOC_COUNT EQUAL 1)
    message(FATAL_ERROR "OpenOcean SDK must contain exactly one mimalloc library")
endif()
list(GET _OO_MIMALLOC_LIBRARIES 0 _OO_MIMALLOC_LIBRARY)

add_library(OpenOceanSDK::YamlCpp UNKNOWN IMPORTED)
set_target_properties(OpenOceanSDK::YamlCpp PROPERTIES
    IMPORTED_LOCATION "${_OO_SDK_ROOT}/lib/libyaml-cpp.dll.a")
add_library(OpenOceanSDK::LibArchive UNKNOWN IMPORTED)
set_target_properties(OpenOceanSDK::LibArchive PROPERTIES
    IMPORTED_LOCATION "${_OO_SDK_ROOT}/lib/libarchive.dll.a")

add_library(OpenOceanSDK::Core STATIC IMPORTED)
set_target_properties(OpenOceanSDK::Core PROPERTIES
    IMPORTED_LOCATION "${_OO_SDK_ROOT}/lib/libopenocean_core.a"
    INTERFACE_INCLUDE_DIRECTORIES
        "${_OO_SDK_ROOT}/include;${_OO_SDK_ROOT}/third-party/include"
    INTERFACE_COMPILE_FEATURES cxx_std_20
    INTERFACE_LINK_LIBRARIES
        "OpenOceanSDK::YamlCpp;OpenOceanSDK::LibArchive;${_OO_MIMALLOC_LIBRARY};psapi;shell32;user32;advapi32;bcrypt")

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
    file(GLOB _oo_sdk_runtime_dlls "${_OO_SDK_ROOT}/runtime/*.dll")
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
        COMMAND ${OO_PLUGIN_TARGET}_spec_exporter
                "$<TARGET_FILE:${OO_PLUGIN_WORKER}>" "${_spec}"
        DEPENDS ${OO_PLUGIN_TARGET}_spec_exporter ${OO_PLUGIN_WORKER}
                "${_binding_header}" "${_binding_source}"
        VERBATIM)
    add_custom_command(
        OUTPUT "${_output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_output_dir}"
        COMMAND "${CMAKE_COMMAND}" -E rm -f "${_output}"
        COMMAND "${_builder}" build --spec "${_spec}" --output "${_output}"
        DEPENDS "${_spec}" ${OO_PLUGIN_WORKER}
        VERBATIM)
    add_custom_target(${OO_PLUGIN_TARGET}_apkg ALL DEPENDS "${_output}")
endfunction()
