# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
if(TARGET nuski_html)
  add_executable(test_html tests/test_html.cpp)
  target_link_libraries(test_html PRIVATE Nuski::html nuski_warnings)
  target_compile_definitions(test_html PRIVATE
    NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_html COMMAND test_html)
endif()
