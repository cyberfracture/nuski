# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
if(TARGET nuski_dialogs)
  add_executable(test_dialogs tests/test_dialogs.cpp)
  target_link_libraries(test_dialogs PRIVATE Nuski::dialogs nuski_warnings)
  target_compile_definitions(test_dialogs PRIVATE
    NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_dialogs COMMAND test_dialogs)
endif()
