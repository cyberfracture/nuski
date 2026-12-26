add_executable(bench_nuski tests/bench_nuski.cpp tests/bench_allocations.cpp)
target_link_libraries(bench_nuski PRIVATE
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
