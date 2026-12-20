add_executable(nuski_gallery src/gallery/main.cpp)
target_link_libraries(nuski_gallery PRIVATE Nuski::ui Nuski::gpu Nuski::agent nuski_warnings)
target_compile_definitions(nuski_gallery PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")

add_executable(nuski_gallery_apex src/gallery/apex_main.cpp)
target_link_libraries(nuski_gallery_apex PRIVATE
  Nuski::ui
  Nuski::gpu
  Nuski::agent
  Nuski::i18n
  Nuski::a11y
  Nuski::dock
  Nuski::canvas
  Nuski::pdf
  Nuski::devtools
  Nuski::store
  Nuski::net
  nuski_warnings)
target_compile_definitions(nuski_gallery_apex PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")

if(NUSKI_SANITIZERS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
  set_property(SOURCE src/gallery/apex_main.cpp
    APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:RelWithDebInfo>:-Og>")
endif()

if(NUSKI_BUILD_TESTS)
  add_test(NAME gallery_apex_headless_audit
    COMMAND nuski_gallery_apex --headless-audit
      --export-pdf "${CMAKE_CURRENT_BINARY_DIR}/apex_showcase_test.pdf")
  if(Python3_FOUND)
    add_test(NAME test_nuski_mcp
      COMMAND "${Python3_EXECUTABLE}" -m unittest "${CMAKE_SOURCE_DIR}/tests/test_nuski_mcp.py")
    set_tests_properties(test_nuski_mcp PROPERTIES
      WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
      ENVIRONMENT "NUSKI_APEX_BIN=$<TARGET_FILE:nuski_gallery_apex>")
  endif()
endif()
