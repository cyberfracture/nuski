cmake_minimum_required(VERSION 3.24)
project(Nuski VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(NUSKI_NATIVE "Optimize for the build machine CPU" OFF)
option(NUSKI_SANITIZERS "Enable ASan + UBSan + LSan" OFF)
option(NUSKI_BUILD_TESTS "Build Nuski test suites" ON)
option(NUSKI_BUILD_GALLERY "Build Nuski widget gallery" ON)
option(NUSKI_BUILD_SPIKES "Build Phase 0 platform spikes" OFF)

if(APPLE)
  enable_language(OBJCXX)
  set(CMAKE_OBJCXX_STANDARD 20)
  set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
endif()

include(CheckIPOSupported)
check_ipo_supported(RESULT nuski_ipo_supported OUTPUT nuski_ipo_error)
if(nuski_ipo_supported AND NOT NUSKI_SANITIZERS AND CMAKE_BUILD_TYPE STREQUAL "Release")
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
endif()

add_library(nuski_warnings INTERFACE)
if(MSVC)
  target_compile_options(nuski_warnings INTERFACE /W4 /utf-8 /permissive-)
else()
  target_compile_options(nuski_warnings INTERFACE -Wall -Wextra -Wpedantic)
endif()
if(NUSKI_NATIVE AND NOT MSVC AND NOT CMAKE_CROSSCOMPILING)
  target_compile_options(nuski_warnings INTERFACE -march=native -mtune=native)
endif()
if(NUSKI_SANITIZERS AND NOT MSVC)
  target_compile_options(nuski_warnings INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(nuski_warnings INTERFACE -fsanitize=address,undefined)
endif()

include(CTest)

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_FOUND)
  set(nuski_lint_py_default "${Python3_EXECUTABLE}")
  if(EXISTS "${CMAKE_SOURCE_DIR}/build/lint-venv/bin/python")
    set(nuski_lint_py_default "${CMAKE_SOURCE_DIR}/build/lint-venv/bin/python")
  elseif(EXISTS "/home/user/Documents/CODE/linkula/build/lint-venv/bin/python")
    set(nuski_lint_py_default "/home/user/Documents/CODE/linkula/build/lint-venv/bin/python")
  endif()
  set(NUSKI_LINT_PYTHON "${nuski_lint_py_default}" CACHE FILEPATH "Python interpreter with lizard==1.24.1")
  add_custom_target(complexity-lint
    COMMAND "${NUSKI_LINT_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/lint_complexity.py"
      --json "${CMAKE_BINARY_DIR}/complexity.json"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "Checking Nuski cyclomatic complexity (maximum 10 per function)"
    VERBATIM)
endif()

if(NUSKI_BUILD_SPIKES AND UNIX AND NOT APPLE)
  add_executable(bench_wayland_spike tests/bench_wayland_spike.cpp)
  target_link_libraries(bench_wayland_spike PRIVATE nuski_warnings dl m pthread)
  target_compile_definitions(bench_wayland_spike PRIVATE
    NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
endif()
