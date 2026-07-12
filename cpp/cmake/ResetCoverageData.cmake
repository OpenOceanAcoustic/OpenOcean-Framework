if(NOT DEFINED COVERAGE_BUILD_DIR OR COVERAGE_BUILD_DIR STREQUAL "")
    message(FATAL_ERROR "COVERAGE_BUILD_DIR is required")
endif()

file(GLOB_RECURSE coverage_data_files
     LIST_DIRECTORIES false
     "${COVERAGE_BUILD_DIR}/*.gcda")

if(coverage_data_files)
    file(REMOVE ${coverage_data_files})
endif()

list(LENGTH coverage_data_files removed_count)
message(STATUS "Removed ${removed_count} coverage counter files")
