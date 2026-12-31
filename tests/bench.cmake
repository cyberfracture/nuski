add_executable(bench_nuski tests/bench_nuski.cpp tests/bench_allocations.cpp)
target_link_libraries(bench_nuski PRIVATE
  Nuski::richtext
  Nuski::gpu
  Nuski::canvas
  Nuski::store
  Nuski::a11y
  Nuski::pdf
  Nuski::window
  Nuski::agent
  Nuski::ui
  Nuski::gfx
  Nuski::core
  nuski_warnings)
target_compile_definitions(bench_nuski PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME bench_nuski_smoke COMMAND bench_nuski --smoke)

add_executable(test_bench_allocations tests/test_bench_allocations.cpp tests/bench_allocations.cpp)
target_link_libraries(test_bench_allocations PRIVATE nuski_warnings)
if(UNIX AND NOT APPLE)
  target_link_libraries(test_bench_allocations PRIVATE pthread)
endif()
add_test(NAME test_bench_allocations COMMAND test_bench_allocations)

add_executable(compare-nuski benchmarks/nuski.cpp)
target_link_libraries(compare-nuski PRIVATE Nuski::gfx nuski_warnings)

if(Python3_FOUND)
  add_executable(nuski_bench src/workbench/main.cpp src/workbench/report.cpp)
  target_link_libraries(nuski_bench PRIVATE Nuski::app Nuski::agent Nuski::canvas nuski_warnings)
  file(TO_CMAKE_PATH "${Python3_EXECUTABLE}" bench_python)
  target_compile_definitions(nuski_bench PRIVATE BENCH_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
    BENCH_BUILD="${CMAKE_CURRENT_BINARY_DIR}" BENCH_PYTHON="${bench_python}"
    BENCH_RELEASE=$<AND:$<CONFIG:Release>,$<BOOL:${NUSKI_INSTALL}>>)
  add_dependencies(nuski_bench compare-nuski)
  add_test(NAME benchmark_workbench COMMAND nuski_bench --headless-audit)
  add_test(NAME benchmark_comparison COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_comparison.py" "$<TARGET_FILE:nuski_bench>" "$<TARGET_FILE:compare-nuski>")
  set_tests_properties(benchmark_comparison PROPERTIES TIMEOUT 240)
endif()

add_executable(desktop-nuski benchmarks/desktop/nuski.cpp)
target_link_libraries(desktop-nuski PRIVATE Nuski::app nuski_warnings)
if(TARGET nuski_bench)
  add_dependencies(nuski_bench desktop-nuski)
endif()

if(APPLE AND NUSKI_METAL_PROBE)
  target_compile_definitions(nuski_gpu PRIVATE NUSKI_METAL_PROBE)
  add_executable(desktop-nuski-metal benchmarks/metal/nuski.mm)
  target_compile_definitions(desktop-nuski-metal PRIVATE NUSKI_METAL_PROBE)
  target_compile_options(desktop-nuski-metal PRIVATE -fobjc-arc)
  target_link_libraries(desktop-nuski-metal PRIVATE Nuski::app nuski_warnings)
endif()

if(WIN32 AND NUSKI_D3D12_PROBE)
  target_compile_definitions(nuski_gpu PRIVATE NUSKI_D3D12_PROBE)
endif()
