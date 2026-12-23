# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
if(TARGET nuski_richtext)
  add_executable(test_richtext tests/test_richtext.cpp)
  target_link_libraries(test_richtext PRIVATE Nuski::richtext nuski_warnings)
  target_compile_definitions(test_richtext PRIVATE
    NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_richtext COMMAND test_richtext)
endif()
