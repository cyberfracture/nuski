add_executable(test_layout_spring_dsl tests/test_layout_spring_dsl.cpp)
target_link_libraries(test_layout_spring_dsl PRIVATE nuski_ui nuski_gfx nuski_core nuski_warnings)
target_compile_definitions(test_layout_spring_dsl PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_layout_spring_dsl COMMAND test_layout_spring_dsl)
