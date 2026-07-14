include_guard(GLOBAL)

get_filename_component(_OO_SDK_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
find_package(yaml-cpp CONFIG REQUIRED)

get_filename_component(_OO_TOOLCHAIN_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
get_filename_component(_OO_TOOLCHAIN_PREFIX "${_OO_TOOLCHAIN_BIN}" DIRECTORY)
find_library(_OO_ARCHIVE_LIBRARY NAMES archive libarchive
    HINTS "${_OO_TOOLCHAIN_PREFIX}/lib" REQUIRED)

add_library(OpenOceanSDK::Core STATIC IMPORTED)
set_target_properties(OpenOceanSDK::Core PROPERTIES
    IMPORTED_LOCATION "${_OO_SDK_ROOT}/lib/libopenocean_core.a"
    INTERFACE_INCLUDE_DIRECTORIES
        "${_OO_SDK_ROOT}/include;${_OO_SDK_ROOT}/third-party/include"
    INTERFACE_COMPILE_FEATURES cxx_std_20
    INTERFACE_LINK_LIBRARIES
        "yaml-cpp::yaml-cpp;${_OO_ARCHIVE_LIBRARY};${_OO_SDK_ROOT}/lib/libmimalloc-debug.a;psapi;shell32;user32;advapi32;bcrypt")

set(OpenOceanSDK_FOUND TRUE)
set(OpenOceanSDK_ROOT "${_OO_SDK_ROOT}")

function(openocean_add_plugin)
    set(_options)
    set(_one_value TARGET BINDING WORKER OUTPUT)
    cmake_parse_arguments(OO_PLUGIN "${_options}" "${_one_value}" "" ${ARGN})
    foreach(_required IN ITEMS TARGET BINDING WORKER OUTPUT)
        if(NOT OO_PLUGIN_${_required})
            message(FATAL_ERROR "openocean_add_plugin requires ${_required}")
        endif()
    endforeach()
    if(NOT TARGET ${OO_PLUGIN_WORKER})
        message(FATAL_ERROR "openocean_add_plugin WORKER must name an existing CMake target")
    endif()

    set(OO_BINDING_TARGET "${OO_PLUGIN_TARGET}")
    set(_exporter_source
        "${CMAKE_CURRENT_BINARY_DIR}/${OO_PLUGIN_TARGET}_spec_exporter.cpp")
    configure_file(
        "${_OO_SDK_ROOT}/cmake/OpenOceanPluginSpecExporter.cpp.in"
        "${_exporter_source}" @ONLY)
    add_executable(${OO_PLUGIN_TARGET}_spec_exporter
        "${OO_PLUGIN_BINDING}" "${_exporter_source}")
    target_link_libraries(${OO_PLUGIN_TARGET}_spec_exporter PRIVATE OpenOceanSDK::Core)

    get_filename_component(_output "${OO_PLUGIN_OUTPUT}" ABSOLUTE
                           BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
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
                "${OO_PLUGIN_BINDING}"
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
