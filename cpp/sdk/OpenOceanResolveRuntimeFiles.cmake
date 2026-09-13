cmake_minimum_required(VERSION 3.24)
if(NOT EXECUTABLE OR NOT OUTPUT OR NOT SDK_RUNTIME)
    message(FATAL_ERROR "Runtime dependency locking requires EXECUTABLE, OUTPUT and SDK_RUNTIME")
endif()
if(WIN32)
    set(_exclude "[Ww][Ii][Nn][Dd][Oo][Ww][Ss][/\\\\][Ss][Yy][Ss][Tt][Ee][Mm]32[/\\\\]")
else()
    set(_exclude "/ld-linux[^/]*\\.so" "/lib(c|m|pthread|dl|rt|resolv)\\.so")
endif()
file(GET_RUNTIME_DEPENDENCIES EXECUTABLES "${EXECUTABLE}"
    DIRECTORIES "${SDK_RUNTIME}"
    RESOLVED_DEPENDENCIES_VAR _resolved UNRESOLVED_DEPENDENCIES_VAR _unresolved
    PRE_EXCLUDE_REGEXES "api-ms-" "ext-ms-" POST_EXCLUDE_REGEXES ${_exclude})
if(_unresolved)
    message(FATAL_ERROR "Worker runtime dependency closure is incomplete: ${_unresolved}")
endif()
# The manifest is a strict newline-delimited path whitelist, consumed and hashed
# by the exporter; it is never a request to enumerate a worker directory.
file(WRITE "${OUTPUT}" "")
foreach(_file IN LISTS _resolved)
    if(_file MATCHES "[\r\n]")
        message(FATAL_ERROR "Runtime file path contains a forbidden line separator")
    endif()
    file(APPEND "${OUTPUT}" "${_file}\n")
endforeach()
