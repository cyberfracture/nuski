add_executable(test_gpu_parity tests/test_gpu_parity.cpp)
target_link_libraries(test_gpu_parity PRIVATE nuski_gpu nuski_gfx nuski_core nuski_warnings)
add_test(NAME test_gpu_hybrid COMMAND test_gpu_parity --hybrid)
add_test(NAME test_gpu_parity COMMAND test_gpu_parity)
set_tests_properties(test_gpu_parity PROPERTIES SKIP_RETURN_CODE 77)
if(UNIX AND NOT APPLE)
  # Mesa ICDs retain process-global allocations after the Vulkan loader closes.
  set_tests_properties(test_gpu_parity PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()
