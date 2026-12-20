if(TARGET nuski_devtools)
  add_executable(test_devtools_passive_audit tests/test_devtools_passive_audit.cpp)
  target_link_libraries(test_devtools_passive_audit PRIVATE Nuski::devtools Nuski::agent nuski_warnings)
  target_compile_definitions(test_devtools_passive_audit PRIVATE
    NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_devtools_passive_audit COMMAND test_devtools_passive_audit)
endif()

if(TARGET nuski_agent)
  add_executable(test_audit_sweep tests/test_audit_sweep.cpp)
  target_link_libraries(test_audit_sweep PRIVATE Nuski::agent nuski_warnings)
  target_compile_definitions(test_audit_sweep PRIVATE
    NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_audit_sweep COMMAND test_audit_sweep)
endif()
