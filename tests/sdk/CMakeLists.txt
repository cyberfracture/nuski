# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
cmake_minimum_required(VERSION 3.24)
project(NuskiInstalledHeaders LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Nuski CONFIG REQUIRED COMPONENTS
  core gfx window gpu ui agent i18n a11y desktop dock canvas pdf devtools store net
  NO_DEFAULT_PATH)
add_subdirectory("${STARTER}" app)

# Derive the list from the source tree so a missing installed header fails too.
# Each translation unit sees just one include and the exported target's paths.
set(headers "${CMAKE_CURRENT_SOURCE_DIR}/../../include")
file(GLOB_RECURSE public RELATIVE "${headers}" "${headers}/nuski/*.h" "${headers}/nuski/*.hpp")
add_library(public_headers OBJECT)
target_link_libraries(public_headers PRIVATE Nuski::core)
foreach(header IN LISTS public)
  string(MAKE_C_IDENTIFIER "${header}" unit)
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/${unit}.cpp" "#include <${header}>\n")
  target_sources(public_headers PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/${unit}.cpp")
endforeach()
if(MSVC)
  target_compile_options(public_headers PRIVATE /W4 /utf-8 /permissive-)
else()
  target_compile_options(public_headers PRIVATE -Wall -Wextra -Wpedantic)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_link_options(nuski_consumer PRIVATE -Werror)
  endif()
endif()
