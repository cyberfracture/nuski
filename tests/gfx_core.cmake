add_executable(test_gfx_core tests/test_gfx_core.cpp)
target_link_libraries(test_gfx_core PRIVATE nuski_gfx nuski_warnings)
add_test(NAME gfx_core COMMAND test_gfx_core)
