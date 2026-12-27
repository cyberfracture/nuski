add_executable(test_gfx_font tests/test_gfx_font.cpp)
target_link_libraries(test_gfx_font PRIVATE nuski_gfx nuski_warnings)
target_compile_definitions(test_gfx_font PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_gfx_font COMMAND test_gfx_font)

add_executable(test_terminal_text tests/test_terminal_text.cpp)
target_link_libraries(test_terminal_text PRIVATE nuski_ui nuski_gfx nuski_core nuski_warnings)
add_test(NAME test_terminal_text COMMAND test_terminal_text)
