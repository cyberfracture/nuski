# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
cmake_minimum_required(VERSION 3.24)
project(NuskiSourceConsumer LANGUAGES CXX)

# Exercise the README's FetchContent path offline. A parent project can build
# Release without LTO, which exposes different optimizer diagnostics.
include(FetchContent)
FetchContent_Declare(Nuski SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(NUSKI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(NUSKI_BUILD_GALLERY OFF CACHE BOOL "" FORCE)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF)
FetchContent_MakeAvailable(Nuski)

get_target_property(core_ipo Nuski::core INTERPROCEDURAL_OPTIMIZATION_RELEASE)
if(core_ipo)
  message(FATAL_ERROR "Nuski must respect the parent project's Release LTO setting")
endif()

add_executable(source_consumer ../minimal_size_probe.cpp)
set_target_properties(source_consumer PROPERTIES RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(source_consumer PRIVATE Nuski::ui Nuski::gpu)
target_compile_definitions(source_consumer PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/test_sans.ttf")

enable_testing()
add_executable(source_starter ../../examples/minimal_starter/main.cpp)
add_executable(source_settings ../../examples/settings/main.cpp)
foreach(example IN ITEMS source_starter source_settings)
  target_link_libraries(${example} PRIVATE Nuski::app Nuski::agent)
  if(MSVC)
    target_compile_options(${example} PRIVATE /W4 /utf-8 /permissive-)
  else()
    target_compile_options(${example} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  add_dependencies(source_consumer ${example})
  add_test(NAME ${example} COMMAND ${example} --headless-audit)
endforeach()
add_test(NAME source_consumer COMMAND source_consumer)
