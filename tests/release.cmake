# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

if(NUSKI_INSTALL)
  add_test(NAME installed_sdk COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/test_installed_sdk.py" "${CMAKE_BINARY_DIR}"
    "${CMAKE_CXX_COMPILER}" "${CMAKE_GENERATOR}")
  set_tests_properties(installed_sdk PROPERTIES RUN_SERIAL TRUE TIMEOUT 900)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(apps "$<TARGET_FILE:nuski_minimal>")
  if(NUSKI_BUILD_GALLERY)
    list(APPEND apps "$<TARGET_FILE:nuski_gallery>" "$<TARGET_FILE:nuski_gallery_apex>")
  endif()
  add_test(NAME linux_runtime_contract COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/scripts/check_contracts.py" --binaries ${apps})
  add_test(NAME release_benchmarks COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/test_benchmarks.py" "$<TARGET_FILE:bench_nuski>"
    "${CMAKE_BINARY_DIR}/benchmarks.json")
  set_tests_properties(release_benchmarks PROPERTIES RUN_SERIAL TRUE TIMEOUT 300 LABELS performance)
endif()
