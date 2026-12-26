# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
add_executable(test_foundations tests/test_foundations.cpp)
target_link_libraries(test_foundations PRIVATE Nuski::ui nuski_warnings)
target_compile_definitions(test_foundations PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
foreach(suite IN ITEMS tasks items actions stability)
  add_test(NAME foundation_${suite} COMMAND test_foundations ${suite})
endforeach()
set_property(TEST foundation_stability APPEND PROPERTY LABELS stability)
set_property(TEST foundation_tasks APPEND PROPERTY LABELS property)
