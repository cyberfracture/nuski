add_executable(test_a11y_bridges tests/test_a11y_bridges.cpp)
target_link_libraries(test_a11y_bridges PRIVATE Nuski::a11y nuski_warnings)
add_test(NAME test_a11y_bridges COMMAND test_a11y_bridges)
set_tests_properties(test_a11y_bridges PROPERTIES TIMEOUT 30 ENVIRONMENT "DBUS_SESSION_BUS_ADDRESS=")

add_executable(test_os_edge_cases_ui tests/test_os_edge_cases_ui.cpp)
target_link_libraries(test_os_edge_cases_ui PRIVATE Nuski::a11y Nuski::ui Nuski::gfx Nuski::core nuski_warnings)
target_compile_definitions(test_os_edge_cases_ui PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_os_edge_cases_ui COMMAND test_os_edge_cases_ui)

if(APPLE)
  add_executable(test_cocoa_accessibility tests/test_cocoa_accessibility.mm)
  target_link_libraries(test_cocoa_accessibility PRIVATE Nuski::app nuski_warnings "-framework AppKit")
  target_compile_options(test_cocoa_accessibility PRIVATE -fobjc-arc)
  target_compile_definitions(test_cocoa_accessibility PRIVATE
    NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_cocoa_accessibility COMMAND test_cocoa_accessibility)
  set_tests_properties(test_cocoa_accessibility PROPERTIES TIMEOUT 30)
elseif(WIN32)
  add_executable(test_win32_accessibility tests/test_win32_accessibility.cpp)
  target_link_libraries(test_win32_accessibility PRIVATE Nuski::app nuski_warnings
    user32 ole32 oleaut32 uiautomationcore)
  target_compile_definitions(test_win32_accessibility PRIVATE
    NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_win32_accessibility COMMAND test_win32_accessibility)
  set_tests_properties(test_win32_accessibility PROPERTIES TIMEOUT 60)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND Python3_FOUND)
  add_executable(test_atspi_desktop tests/test_atspi_desktop.cpp)
  target_link_libraries(test_atspi_desktop PRIVATE Nuski::app nuski_warnings)
  target_compile_definitions(test_atspi_desktop PRIVATE
    NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_atspi_desktop COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/test_atspi_desktop.py" "$<TARGET_FILE:test_atspi_desktop>")
  set_tests_properties(test_atspi_desktop PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
endif()
