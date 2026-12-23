# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
if(TARGET nuski_desktop)
  add_executable(test_desktop tests/test_desktop.cpp)
  target_link_libraries(test_desktop PRIVATE Nuski::desktop nuski_warnings)
  add_test(NAME test_desktop COMMAND test_desktop)
  set_tests_properties(test_desktop PROPERTIES TIMEOUT 20)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(test_dbus_fd tests/test_dbus_fd.cpp)
    target_link_libraries(test_dbus_fd PRIVATE Nuski::desktop nuski_warnings)
    add_test(NAME test_dbus_fd COMMAND test_dbus_fd)
    set_tests_properties(test_dbus_fd PROPERTIES TIMEOUT 20)
  endif()
endif()
