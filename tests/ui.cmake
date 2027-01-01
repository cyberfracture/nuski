# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
add_executable(test_ui tests/test_ui.cpp)
target_link_libraries(test_ui PRIVATE nuski_ui nuski_gfx nuski_core nuski_warnings)
target_compile_definitions(test_ui PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_ui COMMAND test_ui)

add_executable(test_composition tests/test_composition.cpp)
target_link_libraries(test_composition PRIVATE Nuski::ui nuski_warnings)
target_compile_definitions(test_composition PRIVATE NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_composition COMMAND test_composition)

add_executable(test_text_input tests/test_text_input.cpp)
target_link_libraries(test_text_input PRIVATE Nuski::ui Nuski::richtext nuski_warnings)
target_compile_definitions(test_text_input PRIVATE NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_text_input COMMAND test_text_input)

add_executable(test_buttons tests/test_buttons.cpp)
target_link_libraries(test_buttons PRIVATE Nuski::ui nuski_warnings)
target_compile_definitions(test_buttons PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_buttons COMMAND test_buttons)

add_executable(test_theme_buttons tests/test_theme_buttons.cpp)
target_link_libraries(test_theme_buttons PRIVATE Nuski::ui nuski_warnings)
target_compile_definitions(test_theme_buttons PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_theme_buttons COMMAND test_theme_buttons)

add_executable(test_toolbar_button tests/test_toolbar_button.cpp)
target_link_libraries(test_toolbar_button PRIVATE Nuski::ui nuski_warnings)
target_compile_definitions(test_toolbar_button PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_toolbar_button COMMAND test_toolbar_button)

add_executable(test_editor_reflow tests/test_editor_reflow.cpp)
target_link_libraries(test_editor_reflow PRIVATE Nuski::ui nuski_warnings)
target_compile_definitions(test_editor_reflow PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME editor_reflow COMMAND test_editor_reflow)

add_executable(test_desktop_controls tests/test_desktop_controls.cpp)
target_link_libraries(test_desktop_controls PRIVATE Nuski::agent Nuski::ui Nuski::gfx Nuski::core nuski_warnings)
target_compile_definitions(test_desktop_controls PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_desktop_controls COMMAND test_desktop_controls)

add_executable(test_data_chrome tests/test_data_chrome.cpp)
target_link_libraries(test_data_chrome PRIVATE Nuski::agent Nuski::ui Nuski::gfx Nuski::core nuski_warnings)
target_compile_definitions(test_data_chrome PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_data_chrome COMMAND test_data_chrome)

add_executable(test_spec_probe tests/test_spec_probe.cpp)
target_link_libraries(test_spec_probe PRIVATE Nuski::ui Nuski::agent Nuski::core nuski_warnings)
target_compile_definitions(test_spec_probe PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_spec_probe COMMAND test_spec_probe)
add_executable(test_ui_desktop_additions tests/test_ui_desktop_additions.cpp)
target_link_libraries(test_ui_desktop_additions PRIVATE nuski_canvas nuski_ui nuski_gfx nuski_core nuski_warnings)
target_compile_definitions(test_ui_desktop_additions PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_ui_desktop_additions COMMAND test_ui_desktop_additions)

add_executable(test_dataviews_rich tests/test_dataviews_rich.cpp)
target_link_libraries(test_dataviews_rich PRIVATE Nuski::ui nuski_warnings)
target_compile_definitions(test_dataviews_rich PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_dataviews_rich COMMAND test_dataviews_rich)

add_executable(test_dnd tests/test_dnd.cpp)
target_link_libraries(test_dnd PRIVATE Nuski::ui nuski_warnings)
target_compile_definitions(test_dnd PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_dnd COMMAND test_dnd)
add_executable(test_compact_desktop tests/test_compact_desktop.cpp)
target_link_libraries(test_compact_desktop PRIVATE nuski_ui nuski_gfx nuski_core nuski_warnings)
target_compile_definitions(test_compact_desktop PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_compact_desktop COMMAND test_compact_desktop)
