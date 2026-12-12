add_executable(test_window tests/test_window.cpp)
target_link_libraries(test_window PRIVATE nuski_window nuski_warnings)
add_test(NAME window COMMAND test_window)
