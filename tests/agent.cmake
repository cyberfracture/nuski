add_executable(test_agent tests/test_agent.cpp)
target_link_libraries(test_agent PRIVATE Nuski::agent nuski_warnings)
target_compile_definitions(test_agent PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_agent COMMAND test_agent)
if(NUSKI_BUILD_GALLERY)
  add_test(NAME gallery_headless_audit COMMAND nuski_gallery --headless-audit)
endif()
