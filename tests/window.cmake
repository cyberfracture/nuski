# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_executable(test_window tests/test_window.cpp)
target_link_libraries(test_window PRIVATE nuski_window nuski_warnings)
add_test(NAME window COMMAND test_window)

add_executable(test_window_dnd_clip tests/test_window_dnd_clip.cpp)
target_link_libraries(test_window_dnd_clip PRIVATE Nuski::window nuski_warnings)
add_test(NAME test_window_dnd_clip COMMAND test_window_dnd_clip)

add_executable(test_window_close_clipboard tests/test_window_close_clipboard.cpp)
target_link_libraries(test_window_close_clipboard PRIVATE Nuski::window nuski_warnings)
add_test(NAME test_window_close_clipboard COMMAND test_window_close_clipboard)

add_executable(test_os_edge_cases_window tests/test_os_edge_cases_window.cpp)
target_link_libraries(test_os_edge_cases_window PRIVATE Nuski::window Nuski::ui Nuski::gfx Nuski::core nuski_warnings)
target_compile_definitions(test_os_edge_cases_window PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_os_edge_cases_window COMMAND test_os_edge_cases_window)

if(WIN32)
  add_executable(test_win32_frame tests/test_win32_frame.cpp)
  target_link_libraries(test_win32_frame PRIVATE Nuski::ui Nuski::window nuski_warnings user32)
  target_compile_definitions(test_win32_frame PRIVATE NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME win32_frame COMMAND test_win32_frame)
elseif(APPLE)
  add_executable(test_cocoa_ime tests/test_cocoa_ime.mm)
  target_link_libraries(test_cocoa_ime PRIVATE Nuski::ui nuski_warnings "-framework AppKit")
  target_compile_options(test_cocoa_ime PRIVATE -fobjc-arc)
  target_compile_definitions(test_cocoa_ime PRIVATE NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME cocoa_ime COMMAND test_cocoa_ime)
  add_executable(test_cocoa_drop tests/desktop_interop/macos_drop.mm)
  target_link_libraries(test_cocoa_drop PRIVATE Nuski::window nuski_warnings "-framework AppKit")
  target_compile_options(test_cocoa_drop PRIVATE -fobjc-arc)
  add_test(NAME test_cocoa_drop COMMAND test_cocoa_drop)
  set_tests_properties(test_cocoa_drop PROPERTIES TIMEOUT 60)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  if(Python3_FOUND)
    add_test(NAME wayland_input COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_SOURCE_DIR}/tests/test_wayland_input.py" "$<TARGET_FILE:test_window>")
    add_test(NAME wayland_composition COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_SOURCE_DIR}/tests/test_wayland_input.py" "$<TARGET_FILE:test_composition>" --ime)
    add_test(NAME wayland_privacy COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_SOURCE_DIR}/tests/test_wayland_input.py" "$<TARGET_FILE:test_composition>" --privacy)
    add_test(NAME wayland_decorations COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_SOURCE_DIR}/tests/test_wayland_input.py" "$<TARGET_FILE:test_window>" --frames)
    add_test(NAME x11_decorations COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_SOURCE_DIR}/tests/test_x11_frames.py" "$<TARGET_FILE:test_window>")
    set_tests_properties(wayland_input wayland_composition wayland_privacy wayland_decorations x11_decorations
      PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
  endif()
  # The legacy fallback tests use fake zenity and kdialog executables.
  set_tests_properties(test_os_edge_cases_window PROPERTIES ENVIRONMENT "DBUS_SESSION_BUS_ADDRESS=")
  add_executable(test_portal_dialog tests/test_portal_dialog.cpp)
  target_link_libraries(test_portal_dialog PRIVATE Nuski::window Nuski::core nuski_warnings)
  add_test(NAME portal_dialog COMMAND test_portal_dialog)
  set_tests_properties(portal_dialog PROPERTIES TIMEOUT 30)
endif()

if(Python3_FOUND AND (APPLE OR WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
  add_executable(test_native_transfer tests/test_native_transfer.cpp)
  target_link_libraries(test_native_transfer PRIVATE Nuski::window nuski_warnings)
  # These peers use platform formats directly and never link the framework.
  if(APPLE)
    add_executable(native_clipboard_peer tests/desktop_interop/macos_peer.mm)
    target_link_libraries(native_clipboard_peer PRIVATE nuski_warnings "-framework AppKit")
    target_compile_options(native_clipboard_peer PRIVATE -fobjc-arc)
  elseif(WIN32)
    target_sources(test_native_transfer PRIVATE tests/desktop_interop/windows_drop.cpp)
    add_executable(native_clipboard_peer tests/desktop_interop/windows_peer.cpp)
    target_link_libraries(native_clipboard_peer PRIVATE nuski_warnings user32 shell32 windowscodecs ole32)
  endif()
  if(TARGET native_clipboard_peer)
    add_test(NAME native_peer COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_SOURCE_DIR}/tests/test_native_transfer.py" "$<TARGET_FILE:test_native_transfer>"
      --peer "$<TARGET_FILE:native_clipboard_peer>")
    set_tests_properties(native_peer PROPERTIES TIMEOUT 60)
  endif()
  if(NOT WIN32 OR "$ENV{NUSKI_ISOLATED_CLIPBOARD}" MATCHES "^(1|private)$")
    add_test(NAME native_transfer COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_SOURCE_DIR}/tests/test_native_transfer.py" "$<TARGET_FILE:test_native_transfer>")
    set_tests_properties(native_transfer PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
      # Both wrappers ask xvfb-run -a for a display. Simultaneous starts can
      # select the same free number before either X server has acquired it.
      set_tests_properties(native_transfer x11_decorations PROPERTIES RESOURCE_LOCK nuski_xvfb)
    endif()
  endif()
endif()

add_executable(test_terminal_window tests/test_terminal_window.cpp)
target_link_libraries(test_terminal_window PRIVATE Nuski::window nuski_warnings)
if(TARGET nuski_dock)
  target_link_libraries(test_terminal_window PRIVATE Nuski::dock)
  target_compile_definitions(test_terminal_window PRIVATE
    NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
endif()
add_test(NAME test_terminal_window COMMAND test_terminal_window)
