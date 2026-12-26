# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_executable(nuski_interop_linux_xcb tests/desktop_interop/linux_xcb.cpp)
target_link_libraries(nuski_interop_linux_xcb PRIVATE Nuski::window nuski_warnings)
add_executable(nuski_interop_kwin tests/desktop_interop/wayland/probe.cpp)
target_link_libraries(nuski_interop_kwin PRIVATE Nuski::ui nuski_warnings)
add_custom_target(nuski_desktop_interop DEPENDS nuski_interop_linux_xcb nuski_interop_kwin)

add_test(NAME xcb_desktop COMMAND "${Python3_EXECUTABLE}"
  "${CMAKE_SOURCE_DIR}/tests/desktop_interop/linux_xcb.py" "$<TARGET_FILE:nuski_interop_linux_xcb>")
set(kwin_runner "${CMAKE_SOURCE_DIR}/tests/desktop_interop/wayland/run_kwin.py")
add_test(NAME kwin_scale COMMAND "${Python3_EXECUTABLE}" "${kwin_runner}" "$<TARGET_FILE:nuski_interop_kwin>")
add_test(NAME kwin_ime COMMAND "${Python3_EXECUTABLE}" "${kwin_runner}" "$<TARGET_FILE:nuski_interop_kwin>" --ime)
set_tests_properties(xcb_desktop kwin_scale kwin_ime PROPERTIES SKIP_RETURN_CODE 77 RUN_SERIAL TRUE TIMEOUT 180)
