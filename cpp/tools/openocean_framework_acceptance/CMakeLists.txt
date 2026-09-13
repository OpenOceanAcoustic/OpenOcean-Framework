add_executable(openocean_framework_acceptance main.cpp)
add_executable(openocean_acceptance_worker worker.cpp)
foreach(target openocean_framework_acceptance openocean_acceptance_worker)
  target_link_libraries(${target} PRIVATE openocean_core)
  target_compile_features(${target} PRIVATE cxx_std_20)
  target_compile_definitions(${target} PRIVATE "OO_GIT_COMMIT=\"${OO_GIT_COMMIT}\"" "OO_BUILD_CONFIGURATION=\"$<CONFIG>\"")
  oo_apply_compiler_warnings(${target})
  oo_set_runtime_output(${target} "${OO_CORE_BIN_DIR}")
  oo_copy_mingw_runtime_dlls(${target})
endforeach()
find_package(Python3 COMPONENTS Interpreter QUIET)
if(OPENOCEAN_BUILD_TESTS AND Python3_Interpreter_FOUND)
  add_test(NAME test_framework_acceptance_evidence
    COMMAND "${Python3_EXECUTABLE}" -m unittest discover
      -s "${CMAKE_SOURCE_DIR}/scripts/acceptance/tests" -v)
  add_test(NAME test_framework_acceptance_engine_smoke
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/acceptance/smoke.py"
      --runner "$<TARGET_FILE:openocean_framework_acceptance>"
      --worker "$<TARGET_FILE:openocean_acceptance_worker>")
  set_tests_properties(test_framework_acceptance_evidence PROPERTIES LABELS "acceptance;unit")
  # Six scenarios each have a 120-second process deadline, plus seven bounded
  # rejection probes. Keep the CTest envelope above those existing deadlines;
  # coverage instrumentation can otherwise kill a healthy multi-scenario run.
  set_tests_properties(test_framework_acceptance_engine_smoke PROPERTIES LABELS "acceptance;integration" TIMEOUT 840)
endif()
