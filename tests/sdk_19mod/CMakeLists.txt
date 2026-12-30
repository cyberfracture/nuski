# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
cmake_minimum_required(VERSION 3.24)
project(NuskiAllModules VERSION 1.0.0 LANGUAGES CXX)

if(NOT DEFINED CMAKE_CXX_STANDARD)
  set(CMAKE_CXX_STANDARD 20)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Nuski CONFIG REQUIRED COMPONENTS
  core gfx window gpu ui agent i18n a11y desktop dock canvas pdf devtools editing store net richtext html dialogs app audio holo)

add_executable(nuski_sdk_19mod main.cpp)
# Keep consumers before their dependencies for single-pass archive linking on Apple.
target_link_libraries(nuski_sdk_19mod PRIVATE
  Nuski::app Nuski::html Nuski::richtext Nuski::dialogs Nuski::devtools
  Nuski::agent Nuski::a11y Nuski::dock Nuski::canvas Nuski::desktop
  Nuski::gpu Nuski::holo Nuski::audio Nuski::ui Nuski::pdf Nuski::i18n
  Nuski::editing Nuski::store Nuski::net Nuski::window Nuski::gfx Nuski::core)

if(MSVC)
  target_compile_options(nuski_sdk_19mod PRIVATE /W4 /utf-8 /permissive-)
else()
  target_compile_options(nuski_sdk_19mod PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(APPLE)
  target_link_options(nuski_sdk_19mod PRIVATE "LINKER:-fatal_warnings")
endif()
