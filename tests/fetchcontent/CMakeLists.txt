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
