add_executable(test_a11y_bridges tests/test_a11y_bridges.cpp)
target_link_libraries(test_a11y_bridges PRIVATE Nuski::a11y nuski_warnings)
add_test(NAME test_a11y_bridges COMMAND test_a11y_bridges)
set_tests_properties(test_a11y_bridges PROPERTIES TIMEOUT 30 ENVIRONMENT "DBUS_SESSION_BUS_ADDRESS=")
