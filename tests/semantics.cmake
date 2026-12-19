add_executable(test_semantics tests/test_semantics.cpp)
target_link_libraries(test_semantics PRIVATE Nuski::ui nuski_warnings)
target_compile_definitions(test_semantics PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_semantics COMMAND test_semantics)
