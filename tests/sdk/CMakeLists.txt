# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
cmake_minimum_required(VERSION 3.24)
project(NuskiInstalledHeaders LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Nuski CONFIG REQUIRED COMPONENTS
  core gfx window gpu ui agent i18n a11y desktop dock canvas pdf devtools store net richtext html dialogs app editing audio holo
  NO_DEFAULT_PATH)
add_subdirectory("${STARTER}" app)
configure_file(../fixtures/starter-v0.3.0.cpp.in starter-v0.3.0.cpp COPYONLY)
add_executable(frozen_consumer "${CMAKE_CURRENT_BINARY_DIR}/starter-v0.3.0.cpp")
# The agent library depends on UI. Keep that order for CMake 3.24 consumers
# so the Apple linker sees each archive only once.
target_link_libraries(frozen_consumer PRIVATE Nuski::agent Nuski::ui)
configure_file(../fixtures/starter-v0.4.0.cpp.in starter-v0.4.0.cpp COPYONLY)
configure_file(../fixtures/window-v0.4.0.cpp.in window-v0.4.0.cpp COPYONLY)
add_executable(frozen_app "${CMAKE_CURRENT_BINARY_DIR}/starter-v0.4.0.cpp"
                          "${CMAKE_CURRENT_BINARY_DIR}/window-v0.4.0.cpp")
target_link_libraries(frozen_app PRIVATE Nuski::app Nuski::agent)
configure_file(../fixtures/consumer-v0.5.0.cpp.in consumer-v0.5.0.cpp COPYONLY)
add_executable(frozen_v050 "${CMAKE_CURRENT_BINARY_DIR}/consumer-v0.5.0.cpp")
target_link_libraries(frozen_v050 PRIVATE Nuski::app Nuski::agent Nuski::dock Nuski::richtext)
target_compile_definitions(frozen_v050 PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/test_sans.ttf")
configure_file(../fixtures/consumer-v0.6.0.cpp.in consumer-v0.6.0.cpp COPYONLY)
add_executable(frozen_v060 "${CMAKE_CURRENT_BINARY_DIR}/consumer-v0.6.0.cpp")
target_link_libraries(frozen_v060 PRIVATE Nuski::app Nuski::agent Nuski::dock Nuski::gpu)
target_compile_definitions(frozen_v060 PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/test_sans.ttf")
configure_file(../fixtures/consumer-v0.7.0.cpp.in consumer-v0.7.0.cpp COPYONLY)
add_executable(frozen_v070 "${CMAKE_CURRENT_BINARY_DIR}/consumer-v0.7.0.cpp")
target_link_libraries(frozen_v070 PRIVATE Nuski::app Nuski::agent Nuski::richtext Nuski::gpu)
target_compile_definitions(frozen_v070 PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/test_sans.ttf")
configure_file(../fixtures/consumer-v0.8.0.cpp.in consumer-v0.8.0.cpp COPYONLY)
add_executable(frozen_v080 "${CMAKE_CURRENT_BINARY_DIR}/consumer-v0.8.0.cpp")
target_link_libraries(frozen_v080 PRIVATE Nuski::core)
configure_file(../fixtures/consumer-v0.9.0.cpp.in consumer-v0.9.0.cpp COPYONLY)
add_executable(frozen_v090 "${CMAKE_CURRENT_BINARY_DIR}/consumer-v0.9.0.cpp")
target_link_libraries(frozen_v090 PRIVATE Nuski::app Nuski::agent Nuski::richtext Nuski::editing Nuski::gpu)
target_compile_definitions(frozen_v090 PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/test_sans.ttf")
configure_file(../fixtures/consumer-v1.0.0.cpp.in consumer-v1.0.0.cpp COPYONLY)
add_executable(frozen_v100 "${CMAKE_CURRENT_BINARY_DIR}/consumer-v1.0.0.cpp")
target_link_libraries(frozen_v100 PRIVATE Nuski::app Nuski::agent Nuski::richtext Nuski::editing Nuski::gpu)
target_compile_definitions(frozen_v100 PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/test_sans.ttf")
configure_file(../fixtures/consumer-v1.1.0.cpp.in consumer-v1.1.0.cpp COPYONLY)
add_executable(frozen_v110 "${CMAKE_CURRENT_BINARY_DIR}/consumer-v1.1.0.cpp")
target_link_libraries(frozen_v110 PRIVATE Nuski::app Nuski::agent Nuski::dock)
target_compile_definitions(frozen_v110 PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/test_sans.ttf")
configure_file(../fixtures/consumer-v1.2.0.cpp.in consumer-v1.2.0.cpp COPYONLY)
add_executable(frozen_v120 "${CMAKE_CURRENT_BINARY_DIR}/consumer-v1.2.0.cpp")
target_link_libraries(frozen_v120 PRIVATE Nuski::app Nuski::agent Nuski::holo Nuski::audio)
target_compile_definitions(frozen_v120 PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/test_sans.ttf")
if(APPLE)
  target_link_options(frozen_consumer PRIVATE "LINKER:-fatal_warnings")
  target_link_options(frozen_app PRIVATE "LINKER:-fatal_warnings")
  target_link_options(frozen_v050 PRIVATE "LINKER:-fatal_warnings")
  target_link_options(frozen_v060 PRIVATE "LINKER:-fatal_warnings")
  target_link_options(frozen_v070 PRIVATE "LINKER:-fatal_warnings")
  target_link_options(frozen_v080 PRIVATE "LINKER:-fatal_warnings")
  target_link_options(frozen_v090 PRIVATE "LINKER:-fatal_warnings")
  target_link_options(frozen_v100 PRIVATE "LINKER:-fatal_warnings")
  target_link_options(frozen_v110 PRIVATE "LINKER:-fatal_warnings")
  target_link_options(frozen_v120 PRIVATE "LINKER:-fatal_warnings")
endif()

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

add_executable(installed_settings "${NUSKI_EXAMPLES}/settings/main.cpp")
target_link_libraries(installed_settings PRIVATE Nuski::app Nuski::agent)
add_executable(installed_composition ../test_composition.cpp)
target_link_libraries(installed_composition PRIVATE Nuski::ui)
target_compile_definitions(installed_composition PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/test_sans.ttf")
foreach(example IN ITEMS frozen_consumer frozen_app frozen_v050 frozen_v060 frozen_v070 frozen_v080 frozen_v090 frozen_v100 frozen_v110 frozen_v120 installed_settings installed_composition)
  if(MSVC)
    target_compile_options(${example} PRIVATE /W4 /utf-8 /permissive-)
  else()
    target_compile_options(${example} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endforeach()
