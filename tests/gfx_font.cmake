add_executable(test_gfx_font tests/test_gfx_font.cpp)
target_link_libraries(test_gfx_font PRIVATE nuski_gfx nuski_warnings)
target_compile_definitions(test_gfx_font PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_gfx_font COMMAND test_gfx_font)
