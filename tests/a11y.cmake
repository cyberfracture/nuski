add_executable(test_a11y_bridges tests/test_a11y_bridges.cpp)
target_link_libraries(test_a11y_bridges PRIVATE Nuski::a11y nuski_warnings)
add_test(NAME test_a11y_bridges COMMAND test_a11y_bridges)
set_tests_properties(test_a11y_bridges PROPERTIES TIMEOUT 30 ENVIRONMENT "DBUS_SESSION_BUS_ADDRESS=")

add_executable(test_os_edge_cases_ui tests/test_os_edge_cases_ui.cpp)
target_link_libraries(test_os_edge_cases_ui PRIVATE Nuski::a11y Nuski::ui Nuski::gfx Nuski::core nuski_warnings)
target_compile_definitions(test_os_edge_cases_ui PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_os_edge_cases_ui COMMAND test_os_edge_cases_ui)
