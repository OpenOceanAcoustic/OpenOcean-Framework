cmake_minimum_required(VERSION 3.24)

foreach(required IN ITEMS SOURCE_BIN PY_ROOT UI_DIST SDK_ROOT PLUGIN_DIST STAGE_ROOT START_SCRIPT)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "OpenOcean release layout requires -D${required}=...")
    endif()
endforeach()

foreach(required_path IN ITEMS SOURCE_BIN PY_ROOT UI_DIST SDK_ROOT PLUGIN_DIST START_SCRIPT)
    if(NOT EXISTS "${${required_path}}")
        message(FATAL_ERROR "OpenOcean release input is missing: ${required_path}=${${required_path}}")
    endif()
endforeach()

file(REMOVE_RECURSE "${STAGE_ROOT}")
file(MAKE_DIRECTORY
    "${STAGE_ROOT}/core"
    "${STAGE_ROOT}/runtime"
    "${STAGE_ROOT}/builder"
    "${STAGE_ROOT}/installer"
    "${STAGE_ROOT}/service"
    "${STAGE_ROOT}/ui"
    "${STAGE_ROOT}/sdk"
    "${STAGE_ROOT}/plugins"
    "${STAGE_ROOT}/workspace")

foreach(component IN ITEMS core runtime builder installer)
    if(NOT IS_DIRECTORY "${SOURCE_BIN}/${component}")
        message(FATAL_ERROR "OpenOcean product component is missing: ${SOURCE_BIN}/${component}")
    endif()
    file(COPY "${SOURCE_BIN}/${component}/" DESTINATION "${STAGE_ROOT}/${component}")
endforeach()

file(COPY "${PY_ROOT}/openocean_service" DESTINATION "${STAGE_ROOT}/service")
file(COPY "${PY_ROOT}/requirements.txt" DESTINATION "${STAGE_ROOT}/service")
file(COPY "${UI_DIST}/" DESTINATION "${STAGE_ROOT}/ui")
file(COPY "${SDK_ROOT}/" DESTINATION "${STAGE_ROOT}/sdk")
file(COPY "${PLUGIN_DIST}/oob_compute.apkg" DESTINATION "${STAGE_ROOT}/plugins")
file(COPY "${PLUGIN_DIST}/oob_shd_writer.apkg" DESTINATION "${STAGE_ROOT}/plugins")
file(COPY "${START_SCRIPT}" DESTINATION "${STAGE_ROOT}")

foreach(required_file IN ITEMS
        "core/openocean_app_host.exe"
        "builder/openocean_plugin_builder.exe"
        "builder/openocean_apkg_validator.exe"
        "installer/openocean_plugin_installer.exe"
        "service/openocean_service/main.py"
        "ui/index.html"
        "sdk/cmake/OpenOceanSDKConfig.cmake"
        "plugins/oob_compute.apkg"
        "plugins/oob_shd_writer.apkg"
        "start_openocean.ps1")
    if(NOT EXISTS "${STAGE_ROOT}/${required_file}")
        message(FATAL_ERROR "Staged release is incomplete: ${required_file}")
    endif()
endforeach()

