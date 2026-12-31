add_executable(test_gpu_parity tests/test_gpu_parity.cpp)
target_link_libraries(test_gpu_parity PRIVATE nuski_gpu Nuski::ui nuski_gfx nuski_core nuski_warnings)
target_compile_definitions(test_gpu_parity PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_gpu_hybrid COMMAND test_gpu_parity --hybrid)
add_test(NAME test_gpu_parity COMMAND test_gpu_parity)
set_tests_properties(test_gpu_parity PROPERTIES SKIP_RETURN_CODE 77)
if(WIN32)
  target_compile_definitions(nuski_gpu PRIVATE NUSKI_D3D12_PARITY_TEST)
  target_compile_definitions(test_gpu_parity PRIVATE NUSKI_D3D12_PARITY_TEST)
  add_test(NAME test_gpu_warp COMMAND test_gpu_parity --warp)
endif()
if(UNIX AND NOT APPLE)
  target_compile_definitions(nuski_gpu PRIVATE NUSKI_VULKAN_PARITY_TEST)
  target_compile_definitions(test_gpu_parity PRIVATE NUSKI_VULKAN_PARITY_TEST)
  # Keep driver frames symbolizable for the module-specific LSan suppressions.
  set_property(TEST test_gpu_parity PROPERTY ENVIRONMENT
    "VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1"
    "LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tests/lsan_gpu.supp"
    "XDG_CACHE_HOME=${CMAKE_CURRENT_BINARY_DIR}/gpu-test-cache")
endif()

add_executable(test_os_edge_cases_gfx tests/test_os_edge_cases_gfx.cpp)
target_link_libraries(test_os_edge_cases_gfx PRIVATE Nuski::gpu Nuski::gfx Nuski::window nuski_warnings)
target_compile_definitions(test_os_edge_cases_gfx PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_os_edge_cases_gfx COMMAND test_os_edge_cases_gfx)

add_executable(test_external_vulkan_renderer tests/test_external_vulkan_renderer.cpp)
target_link_libraries(test_external_vulkan_renderer PRIVATE Nuski::gpu nuski_warnings)
add_test(NAME test_external_vulkan_renderer COMMAND test_external_vulkan_renderer)

add_executable(test_render_paths tests/test_render_paths.cpp)
target_link_libraries(test_render_paths PRIVATE Nuski::gpu nuski_warnings)
add_test(NAME test_render_paths COMMAND test_render_paths)
