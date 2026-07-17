cmake_minimum_required(VERSION 3.24)

foreach(required IN ITEMS TOOLCHAIN_PREFIX SDK_ROOT)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "SDK dependency staging requires ${required}")
    endif()
endforeach()

file(MAKE_DIRECTORY "${SDK_ROOT}/lib" "${SDK_ROOT}/runtime")

foreach(import_library IN ITEMS libyaml-cpp.dll.a libarchive.dll.a)
    set(source "${TOOLCHAIN_PREFIX}/lib/${import_library}")
    if(NOT EXISTS "${source}")
        message(FATAL_ERROR "SDK import library is missing: ${source}")
    endif()
    file(COPY_FILE "${source}" "${SDK_ROOT}/lib/${import_library}"
         ONLY_IF_DIFFERENT)
endforeach()

foreach(runtime IN ITEMS
        libyaml-cpp.dll
        libarchive-13.dll
        libb2-1.dll
        libbz2-1.dll
        libcrypto-3-x64.dll
        libexpat-1.dll
        libgcc_s_seh-1.dll
        libiconv-2.dll
        liblz4.dll
        liblzma-5.dll
        libstdc++-6.dll
        libwinpthread-1.dll
        libzstd.dll
        zlib1.dll)
    set(source "${TOOLCHAIN_PREFIX}/bin/${runtime}")
    if(NOT EXISTS "${source}")
        message(FATAL_ERROR "SDK runtime dependency is missing: ${source}")
    endif()
    file(COPY_FILE "${source}" "${SDK_ROOT}/runtime/${runtime}"
         ONLY_IF_DIFFERENT)
endforeach()
