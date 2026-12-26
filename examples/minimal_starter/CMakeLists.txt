# SPDX-License-Identifier: MIT-0
cmake_minimum_required(VERSION 3.24)
project(__APP_NAME__ VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT TARGET Nuski::app OR NOT TARGET Nuski::agent)
  find_package(Nuski CONFIG REQUIRED COMPONENTS app agent)
endif()

add_executable(__APP_TARGET__ main.cpp)
target_compile_features(__APP_TARGET__ PRIVATE cxx_std_20)
target_link_libraries(__APP_TARGET__ PRIVATE Nuski::app Nuski::agent)

if(MSVC)
  target_compile_options(__APP_TARGET__ PRIVATE /W4 /utf-8 /permissive-)
else()
  target_compile_options(__APP_TARGET__ PRIVATE -Wall -Wextra -Wpedantic)
endif()
