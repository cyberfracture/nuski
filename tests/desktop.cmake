# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
if(TARGET nuski_desktop)
  add_executable(test_desktop tests/test_desktop.cpp)
  target_link_libraries(test_desktop PRIVATE Nuski::desktop nuski_warnings)
  add_test(NAME test_desktop COMMAND test_desktop)
  set_tests_properties(test_desktop PROPERTIES TIMEOUT 20)
endif()
