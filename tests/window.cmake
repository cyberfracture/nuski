add_executable(test_window tests/test_window.cpp)
target_link_libraries(test_window PRIVATE nuski_window nuski_warnings)
add_test(NAME window COMMAND test_window)

add_executable(test_os_edge_cases_window tests/test_os_edge_cases_window.cpp)
target_link_libraries(test_os_edge_cases_window PRIVATE Nuski::window Nuski::ui Nuski::gfx Nuski::core nuski_warnings)
target_compile_definitions(test_os_edge_cases_window PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_os_edge_cases_window COMMAND test_os_edge_cases_window)
