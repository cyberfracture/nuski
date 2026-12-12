add_executable(test_ui tests/test_ui.cpp)
target_link_libraries(test_ui PRIVATE nuski_ui nuski_gfx nuski_core nuski_warnings)
target_compile_definitions(test_ui PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_ui COMMAND test_ui)
