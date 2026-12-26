add_executable(test_window_manager tests/test_window_manager.cpp)
target_link_libraries(test_window_manager PRIVATE nuski_window nuski_warnings)
add_test(NAME test_window_manager COMMAND test_window_manager)

add_executable(test_application tests/test_application.cpp)
target_link_libraries(test_application PRIVATE Nuski::app nuski_warnings)
target_compile_definitions(test_application PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_application COMMAND test_application)
set_tests_properties(test_application PROPERTIES TIMEOUT 30)
