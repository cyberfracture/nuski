# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_test(NAME gallery_headless_audit COMMAND nuski_gallery --headless-audit)
if(Python3_FOUND)
  add_test(NAME gallery_audit_matrix COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_gallery.py" matrix "$<TARGET_FILE:nuski_gallery>")
  add_test(NAME gallery_apex_headless_audit COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_gallery.py" export "$<TARGET_FILE:nuski_gallery_apex>")
  add_test(NAME apex_sweep COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_apex_sweep.py" "$<TARGET_FILE:nuski_gallery_apex>")
  set_tests_properties(apex_sweep PROPERTIES TIMEOUT 510)
  add_test(NAME test_nuski_mcp
    COMMAND "${Python3_EXECUTABLE}" -m unittest "${CMAKE_SOURCE_DIR}/tests/test_nuski_mcp.py")
  # Frame capture has an RPC deadline. Keep the two full gallery sweeps off
  # the CPU while the client waits for PNG encoding on sanitizer builds.
  set_tests_properties(test_nuski_mcp PROPERTIES
    RUN_SERIAL TRUE
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    ENVIRONMENT "NUSKI_APEX_BIN=$<TARGET_FILE:nuski_gallery_apex>")
else()
  add_test(NAME gallery_audit_matrix COMMAND nuski_gallery --audit-matrix)
  add_test(NAME gallery_apex_headless_audit COMMAND nuski_gallery_apex --headless-audit
    --export-pdf "${CMAKE_CURRENT_BINARY_DIR}/apex_showcase_test.pdf")
endif()

add_test(NAME settings_audit COMMAND nuski_settings --headless-audit)
set_tests_properties(settings_audit PROPERTIES TIMEOUT 30)
