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
if(Python3_FOUND AND CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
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

# Modular vertical slice fragments (zero-conflict parallel worktree assembly)
set(NUSKI_CORE_SOURCES "")
set(NUSKI_GFX_SOURCES "")
set(NUSKI_WINDOW_SOURCES "")
set(NUSKI_GPU_SOURCES "")
set(NUSKI_UI_SOURCES "")
set(NUSKI_AGENT_SOURCES "")

foreach(frag
  src/core/runtime.cmake
  src/core/data.cmake
  src/gfx/core.cmake
  src/gfx/font.cmake
  src/window/window.cmake
  src/gpu/gpu.cmake
  src/ui/ui.cmake
  src/agent/agent.cmake)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${frag}")
    include("${CMAKE_CURRENT_SOURCE_DIR}/${frag}")
  endif()
endforeach()

if(NUSKI_CORE_SOURCES)
  add_library(nuski_core STATIC ${NUSKI_CORE_SOURCES})
  add_library(Nuski::core ALIAS nuski_core)
  target_include_directories(nuski_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
  target_link_libraries(nuski_core PRIVATE nuski_warnings)
  if(WIN32)
    target_link_libraries(nuski_core PUBLIC ws2_32 advapi32 shell32)
  elseif(APPLE)
    target_link_libraries(nuski_core PUBLIC "-framework CoreFoundation" "-framework Foundation")
  else()
    target_link_libraries(nuski_core PUBLIC pthread dl m)
  endif()
endif()

if(NUSKI_GFX_SOURCES)
  add_library(nuski_gfx STATIC ${NUSKI_GFX_SOURCES})
  add_library(Nuski::gfx ALIAS nuski_gfx)
  target_include_directories(nuski_gfx PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
  target_link_libraries(nuski_gfx PRIVATE nuski_warnings)
  if(TARGET nuski_core)
    target_link_libraries(nuski_gfx PUBLIC nuski_core)
  endif()
  if(UNIX AND NOT APPLE)
    target_link_libraries(nuski_gfx PUBLIC m)
  endif()
endif()

if(NUSKI_WINDOW_SOURCES)
  add_library(nuski_window STATIC ${NUSKI_WINDOW_SOURCES})
  add_library(Nuski::window ALIAS nuski_window)
  target_include_directories(nuski_window PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
  target_link_libraries(nuski_window PRIVATE nuski_warnings)
  target_link_libraries(nuski_window PUBLIC nuski_core nuski_gfx)
else()
  add_library(nuski_window INTERFACE)
  add_library(Nuski::window ALIAS nuski_window)
  target_include_directories(nuski_window INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
  target_link_libraries(nuski_window INTERFACE nuski_core nuski_gfx)
endif()

if(NUSKI_GPU_SOURCES)
  add_library(nuski_gpu STATIC ${NUSKI_GPU_SOURCES})
  add_library(Nuski::gpu ALIAS nuski_gpu)
  target_include_directories(nuski_gpu PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
  target_link_libraries(nuski_gpu PRIVATE nuski_warnings)
  target_link_libraries(nuski_gpu PUBLIC nuski_gfx nuski_window)
endif()

if(NUSKI_UI_SOURCES)
  add_library(nuski_ui STATIC ${NUSKI_UI_SOURCES})
  add_library(Nuski::ui ALIAS nuski_ui)
  target_include_directories(nuski_ui PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
  target_link_libraries(nuski_ui PRIVATE nuski_warnings)
  target_link_libraries(nuski_ui PUBLIC nuski_gfx nuski_window)
endif()

if(NUSKI_AGENT_SOURCES)
  add_library(nuski_agent STATIC ${NUSKI_AGENT_SOURCES})
  add_library(Nuski::agent ALIAS nuski_agent)
  target_include_directories(nuski_agent PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
  target_link_libraries(nuski_agent PRIVATE nuski_warnings)
  target_link_libraries(nuski_agent PUBLIC nuski_ui nuski_gfx)
endif()

if(NUSKI_BUILD_TESTS)
  foreach(tfrag
    tests/core_runtime.cmake
    tests/core_data.cmake
    tests/gfx_core.cmake
    tests/gfx_font.cmake
    tests/window.cmake
    tests/gpu.cmake
    tests/ui.cmake
    tests/agent.cmake)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${tfrag}")
      include("${CMAKE_CURRENT_SOURCE_DIR}/${tfrag}")
    endif()
  endforeach()
endif()

if(NUSKI_BUILD_GALLERY AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/gallery/gallery.cmake")
  include("${CMAKE_CURRENT_SOURCE_DIR}/src/gallery/gallery.cmake")
endif()

if(NUSKI_BUILD_SPIKES AND UNIX AND NOT APPLE)
  add_executable(bench_wayland_spike tests/bench_wayland_spike.cpp)
  target_link_libraries(bench_wayland_spike PRIVATE nuski_warnings dl m pthread)
  target_compile_definitions(bench_wayland_spike PRIVATE
    NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
endif()
