# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
cmake_minimum_required(VERSION 3.24)
project(NuskiSettings VERSION 0.8.0 LANGUAGES CXX)

if(NOT DEFINED CMAKE_CXX_STANDARD)
  set(CMAKE_CXX_STANDARD 20)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT TARGET Nuski::app OR NOT TARGET Nuski::agent)
  find_package(Nuski CONFIG REQUIRED COMPONENTS app agent)
endif()

add_executable(nuski_settings main.cpp)
target_compile_features(nuski_settings PRIVATE cxx_std_20)
target_link_libraries(nuski_settings PRIVATE Nuski::app Nuski::agent)

if(MSVC)
  target_compile_options(nuski_settings PRIVATE /W4 /utf-8 /permissive-)
else()
  target_compile_options(nuski_settings PRIVATE -Wall -Wextra -Wpedantic)
endif()
