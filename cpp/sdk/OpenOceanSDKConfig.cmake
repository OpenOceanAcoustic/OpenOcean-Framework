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
