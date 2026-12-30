# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
add_executable(test_holo_fb tests/test_holo_fb.cpp)
target_link_libraries(test_holo_fb PRIVATE Nuski::holo nuski_warnings)
add_test(NAME test_holo_fb COMMAND test_holo_fb)

add_executable(test_holo_drafting tests/test_holo_drafting.cpp)
target_link_libraries(test_holo_drafting PRIVATE Nuski::holo nuski_warnings)
add_test(NAME test_holo_drafting COMMAND test_holo_drafting)

add_executable(test_holo_3d_geo tests/test_holo_3d_geo.cpp)
target_link_libraries(test_holo_3d_geo PRIVATE Nuski::holo nuski_warnings)
add_test(NAME test_holo_3d_geo COMMAND test_holo_3d_geo)

add_executable(test_holo_viewport tests/test_holo_viewport.cpp)
target_link_libraries(test_holo_viewport PRIVATE Nuski::holo Nuski::agent nuski_warnings)
target_compile_definitions(test_holo_viewport PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_holo_viewport COMMAND test_holo_viewport)
