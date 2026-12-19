if(TARGET nuski_dock)
  add_executable(test_dock tests/test_dock.cpp)
  target_link_libraries(test_dock PRIVATE Nuski::dock nuski_warnings)
  target_compile_definitions(test_dock PRIVATE
    NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_dock COMMAND test_dock)
endif()
