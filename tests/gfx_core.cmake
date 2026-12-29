add_executable(test_gfx_core tests/test_gfx_core.cpp)
target_link_libraries(test_gfx_core PRIVATE nuski_gfx nuski_warnings)
add_test(NAME gfx_core COMMAND test_gfx_core)

add_executable(test_gfx_codecs tests/test_gfx_codecs.cpp)
target_link_libraries(test_gfx_codecs PRIVATE nuski_gfx nuski_warnings)
add_test(NAME test_gfx_codecs COMMAND test_gfx_codecs)

add_executable(test_gfx_simd_damage tests/test_gfx_simd_damage.cpp)
target_link_libraries(test_gfx_simd_damage PRIVATE nuski_gfx nuski_window nuski_warnings)
add_test(NAME test_gfx_simd_damage COMMAND test_gfx_simd_damage)

add_executable(test_streaming_atlas tests/test_streaming_atlas.cpp)
target_link_libraries(test_streaming_atlas PRIVATE Nuski::ui nuski_warnings)
target_compile_definitions(test_streaming_atlas PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_streaming_atlas COMMAND test_streaming_atlas)
