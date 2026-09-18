cmake_minimum_required(VERSION 3.24)

foreach(required IN ITEMS
        SOURCE_BIN SERVICE_ROOT UI_DIST SDK_ROOT PLUGIN_DIST STAGE_ROOT
        START_SCRIPT VERIFY_SCRIPT README_FILE NOTICES_FILE EXAMPLE_ROOT)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "OpenOcean release layout requires -D${required}=...")
    endif()
endforeach()

foreach(required_path IN ITEMS
        SOURCE_BIN SERVICE_ROOT UI_DIST SDK_ROOT PLUGIN_DIST START_SCRIPT
        VERIFY_SCRIPT README_FILE NOTICES_FILE EXAMPLE_ROOT)
    if(NOT EXISTS "${${required_path}}")
        message(FATAL_ERROR "OpenOcean release input is missing: ${required_path}=${${required_path}}")
    endif()
endforeach()

function(copy_required source relative_path)
    if(NOT EXISTS "${source}")
        message(FATAL_ERROR "Required release file is missing: ${source}")
    endif()
    get_filename_component(destination_directory
        "${STAGE_ROOT}/${relative_path}" DIRECTORY)
    file(MAKE_DIRECTORY "${destination_directory}")
    file(COPY_FILE "${source}" "${STAGE_ROOT}/${relative_path}"
         ONLY_IF_DIFFERENT)
endfunction()

function(copy_component component)
    foreach(executable IN LISTS ARGN)
        copy_required("${SOURCE_BIN}/${component}/${executable}"
                      "${component}/${executable}")
    endforeach()
    file(GLOB runtime_dlls "${SOURCE_BIN}/${component}/*.dll")
    foreach(runtime_dll IN LISTS runtime_dlls)
        get_filename_component(runtime_name "${runtime_dll}" NAME)
        copy_required("${runtime_dll}" "${component}/${runtime_name}")
    endforeach()
endfunction()

file(REMOVE_RECURSE "${STAGE_ROOT}")
file(MAKE_DIRECTORY
    "${STAGE_ROOT}/core"
    "${STAGE_ROOT}/runtime"
    "${STAGE_ROOT}/builder"
    "${STAGE_ROOT}/installer"
    "${STAGE_ROOT}/service/openocean_service"
    "${STAGE_ROOT}/ui"
    "${STAGE_ROOT}/sdk"
    "${STAGE_ROOT}/plugins/bundled"
    "${STAGE_ROOT}/examples/oob"
    "${STAGE_ROOT}/licenses")

copy_component(core openocean_cli.exe openocean_app_host.exe)
copy_component(runtime openocean_runtime_host.exe)
copy_component(builder openocean_plugin_builder.exe openocean_apkg_validator.exe)
copy_component(installer openocean_plugin_installer.exe)

file(COPY "${SERVICE_ROOT}/" DESTINATION "${STAGE_ROOT}/service/openocean_service")
file(COPY "${UI_DIST}/" DESTINATION "${STAGE_ROOT}/ui")
file(COPY "${SDK_ROOT}/" DESTINATION "${STAGE_ROOT}/sdk")
copy_required("${PLUGIN_DIST}/bellhop_compute.apkg"
              "plugins/bundled/bellhop_compute.apkg")
copy_required("${PLUGIN_DIST}/bellhop_shd_writer.apkg"
              "plugins/bundled/bellhop_shd_writer.apkg")
file(COPY "${EXAMPLE_ROOT}/" DESTINATION "${STAGE_ROOT}/examples/oob")
copy_required("${START_SCRIPT}" "start_openocean.ps1")
copy_required("${VERIFY_SCRIPT}" "verify_openocean.ps1")
copy_required("${README_FILE}" "README.zh-CN.md")
copy_required("${NOTICES_FILE}" "licenses/THIRD_PARTY_NOTICES.md")

foreach(required_file IN ITEMS
        "core/openocean_cli.exe"
        "core/openocean_app_host.exe"
        "runtime/openocean_runtime_host.exe"
        "builder/openocean_plugin_builder.exe"
        "builder/openocean_apkg_validator.exe"
        "installer/openocean_plugin_installer.exe"
        "service/openocean_service/openocean_service.exe"
        "ui/index.html"
        "sdk/cmake/OpenOceanSDKConfig.cmake"
        "plugins/bundled/bellhop_compute.apkg"
        "plugins/bundled/bellhop_shd_writer.apkg"
        "start_openocean.ps1"
        "verify_openocean.ps1")
    if(NOT EXISTS "${STAGE_ROOT}/${required_file}")
        message(FATAL_ERROR "Staged release is incomplete: ${required_file}")
    endif()
endforeach()
