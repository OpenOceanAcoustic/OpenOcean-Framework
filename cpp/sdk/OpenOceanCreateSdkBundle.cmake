if(CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Windows)$")
    message(FATAL_ERROR "SDK runtime dependency staging requires a native Linux or Windows build")
endif()
# Generate a relative-path inventory from the same manifests that drive the build.
get_property(_sdk_modules GLOBAL PROPERTY OPENOCEAN_MODULE_TARGETS)
set(_sdk_libraries ${_sdk_modules} mimalloc-static yaml-cpp::yaml-cpp OpenOceanLibArchive)
set(_sdk_inputs "set(SDK_ROOT [==[${OO_SDK_BUNDLE_DIR}]==])\nset(SDK_SOURCE [==[${OO_ROOT}]==])\nset(SDK_GENERATED [==[${CMAKE_BINARY_DIR}/generated]==])\n")
set(_sdk_manifest "set(OO_SDK_SYSTEM ${CMAKE_SYSTEM_NAME})\nset(OO_SDK_COMPILER ${CMAKE_CXX_COMPILER_ID})\nset(OO_SDK_COMPILER_VERSION ${CMAKE_CXX_COMPILER_VERSION})\nset(OO_SDK_POINTER_SIZE ${CMAKE_SIZEOF_VOID_P})\nset(OO_SDK_ARCH [==[${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}]==])\nset(OO_SDK_CONFIGURATION $<CONFIG>)\nset(OO_SDK_MSVC_RUNTIME [==[${CMAKE_MSVC_RUNTIME_LIBRARY}]==])\n")
foreach(_target IN LISTS _sdk_libraries)
    string(REPLACE "::" "_" _key "${_target}")
    string(APPEND _sdk_inputs "list(APPEND SDK_LIBRARIES [==[$<TARGET_LINKER_FILE:${_target}>]==])\n")
    string(APPEND _sdk_manifest "set(OO_SDK_LIBRARY_${_key} [==[$<TARGET_LINKER_FILE_NAME:${_target}>]==])\n")
endforeach()
foreach(_target IN LISTS _sdk_modules)
    string(REGEX REPLACE "^openocean_" "" _module "${_target}")
    string(APPEND _sdk_manifest "list(APPEND OO_SDK_MODULES ${_module})\n")
endforeach()
foreach(_target IN ITEMS openocean_plugin_builder openocean_plugin_installer openocean_apkg_validator)
    string(APPEND _sdk_inputs "list(APPEND SDK_TOOLS [==[$<TARGET_FILE:${_target}>]==])\n")
endforeach()
string(APPEND _sdk_inputs "set(SDK_RUNTIME_SEARCH [==[${OO_TOOLCHAIN_PREFIX}/bin;$<TARGET_FILE_DIR:yaml-cpp::yaml-cpp>]==])\nset(SDK_YAML_INCLUDES [==[$<TARGET_PROPERTY:yaml-cpp::yaml-cpp,INTERFACE_INCLUDE_DIRECTORIES>]==])\nset(CMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM ${CMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM})\nset(CMAKE_GET_RUNTIME_DEPENDENCIES_TOOL ${CMAKE_GET_RUNTIME_DEPENDENCIES_TOOL})\nset(CMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND [==[${CMAKE_OBJDUMP}]==])\n")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/sdk-inputs-$<CONFIG>.cmake" CONTENT "${_sdk_inputs}")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/sdk-manifest-$<CONFIG>.cmake" CONTENT "${_sdk_manifest}")
add_custom_target(openocean_sdk_bundle ALL
    COMMAND "${CMAKE_COMMAND}"
        "-DINPUTS=${CMAKE_BINARY_DIR}/sdk-inputs-$<CONFIG>.cmake"
        "-DMANIFEST=${CMAKE_BINARY_DIR}/sdk-manifest-$<CONFIG>.cmake"
        -P "${CMAKE_SOURCE_DIR}/cmake/OpenOceanStageSdkDependencies.cmake"
    DEPENDS ${_sdk_modules} mimalloc-static
        openocean_plugin_builder openocean_plugin_installer openocean_apkg_validator
    COMMENT "Stage native standalone SDK with module and runtime dependency closure"
    VERBATIM)
