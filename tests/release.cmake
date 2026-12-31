# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_test(NAME fetchcontent_sdk COMMAND "${CMAKE_CTEST_COMMAND}"
  --build-and-test "${CMAKE_CURRENT_SOURCE_DIR}/tests/fetchcontent" "${CMAKE_CURRENT_BINARY_DIR}/fetchcontent"
  --build-generator "${CMAKE_GENERATOR}" --build-config Release --build-target source_consumer --build-noclean
  --build-options "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_COMPILE_WARNING_AS_ERROR=ON
    -DCMAKE_JOB_POOLS=compile=2 -DCMAKE_JOB_POOL_COMPILE=compile
  --test-command "${CMAKE_CTEST_COMMAND}" --output-on-failure --no-tests=error)
set_tests_properties(fetchcontent_sdk PROPERTIES RUN_SERIAL TRUE TIMEOUT 900)

if(NUSKI_INSTALL)
  add_test(NAME installed_sdk COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/test_installed_sdk.py" "${CMAKE_BINARY_DIR}"
    "${CMAKE_CXX_COMPILER}" "${CMAKE_GENERATOR}")
  set_tests_properties(installed_sdk PROPERTIES RUN_SERIAL TRUE TIMEOUT 1800)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(nuski_managed_minimal tests/managed_size_probe.cpp)
  target_link_libraries(nuski_managed_minimal PRIVATE Nuski::app nuski_warnings)
  add_test(NAME managed_minimal COMMAND nuski_managed_minimal --headless)
  set_tests_properties(managed_minimal PROPERTIES TIMEOUT 30)
  set(apps "$<TARGET_FILE:nuski_minimal>" "$<TARGET_FILE:nuski_managed_minimal>"
           "${CMAKE_CURRENT_BINARY_DIR}/fetchcontent/source_consumer")
  if(TARGET nuski_bench)
    list(APPEND apps "$<TARGET_FILE:nuski_bench>" "$<TARGET_FILE:compare-nuski>" "$<TARGET_FILE:desktop-nuski>")
  endif()
  if(NUSKI_BUILD_GALLERY)
    list(APPEND apps "$<TARGET_FILE:nuski_gallery>" "$<TARGET_FILE:nuski_gallery_apex>" "$<TARGET_FILE:nuski_settings>")
  endif()
  add_test(NAME linux_runtime_contract COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/scripts/check_contracts.py" --binaries ${apps}
    --size-report "${CMAKE_CURRENT_BINARY_DIR}/binary-sizes.json"
    --compiler "${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}")
  set_tests_properties(fetchcontent_sdk PROPERTIES FIXTURES_SETUP source_sdk)
  set_tests_properties(linux_runtime_contract PROPERTIES FIXTURES_REQUIRED source_sdk)
  add_test(NAME release_benchmarks COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_SOURCE_DIR}/tests/test_benchmarks.py" "$<TARGET_FILE:bench_nuski>"
    "${CMAKE_BINARY_DIR}/benchmarks.json")
  set_tests_properties(release_benchmarks PROPERTIES RUN_SERIAL TRUE TIMEOUT 300 LABELS performance)
endif()
