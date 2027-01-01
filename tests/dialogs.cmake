# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
if(TARGET nuski_dialogs)
  add_executable(test_dialogs tests/test_dialogs.cpp)
  target_link_libraries(test_dialogs PRIVATE Nuski::dialogs nuski_warnings)
  target_compile_definitions(test_dialogs PRIVATE
    NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_dialogs COMMAND test_dialogs)

  add_executable(test_appearance tests/test_appearance.cpp)
  target_link_libraries(test_appearance PRIVATE Nuski::dialogs nuski_warnings)
  target_compile_definitions(test_appearance PRIVATE
    NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_appearance COMMAND test_appearance)

  add_executable(test_appearance_gallery tests/test_appearance_gallery.cpp)
  target_link_libraries(test_appearance_gallery PRIVATE Nuski::dialogs nuski_warnings)
  target_compile_definitions(test_appearance_gallery PRIVATE
    NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_appearance_gallery COMMAND test_appearance_gallery)

  add_executable(test_preferences_dialog tests/test_preferences_dialog.cpp)
  target_link_libraries(test_preferences_dialog PRIVATE Nuski::dialogs nuski_warnings)
  target_compile_definitions(test_preferences_dialog PRIVATE
    NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_preferences_dialog COMMAND test_preferences_dialog)

  add_executable(test_file_picker_dialog tests/test_file_picker_dialog.cpp)
  target_link_libraries(test_file_picker_dialog PRIVATE Nuski::dialogs nuski_warnings)
  target_compile_definitions(test_file_picker_dialog PRIVATE
    NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_file_picker_dialog COMMAND test_file_picker_dialog)
endif()
