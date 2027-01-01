# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

if(Python3_FOUND)
  add_test(NAME api_compatibility COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/check_api_compat.py")
  add_test(NAME source_contracts COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/check_contracts.py")
  add_test(NAME test_quality COMMAND "${Python3_EXECUTABLE}" -m unittest
    tests/test_quality.py tests/test_pre_push.py)
  set_tests_properties(test_quality PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  add_test(NAME license_check COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/check_licenses.py")
  add_test(NAME api_spec_check
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/check_api_spec.py")
  add_test(NAME test_api_spec_tools
    COMMAND "${Python3_EXECUTABLE}" -m unittest "${CMAKE_SOURCE_DIR}/tests/test_api_spec_tools.py")
  set_tests_properties(test_api_spec_tools PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  add_test(NAME test_qt_migration
    COMMAND "${Python3_EXECUTABLE}" -m unittest tests/test_qt_migration.py)
  set_tests_properties(test_qt_migration PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_test(NAME test_scaffold
    COMMAND "${Python3_EXECUTABLE}" -m unittest "${CMAKE_SOURCE_DIR}/tests/test_scaffold.py")
  set_tests_properties(test_scaffold PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    ENVIRONMENT "CXX=${CMAKE_CXX_COMPILER}")
  add_test(NAME test_sdk_signing
    COMMAND "${Python3_EXECUTABLE}" -m unittest "${CMAKE_SOURCE_DIR}/tests/test_sdk_signing.py")
  set_tests_properties(test_sdk_signing PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  find_program(NUSKI_GLSLC glslc)
  find_program(NUSKI_SPIRV_VAL spirv-val)
  if(NUSKI_GLSLC AND NUSKI_SPIRV_VAL)
    add_test(NAME shader_spv_check
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/compile_shaders.py" --check --portable)
  endif()
endif()
