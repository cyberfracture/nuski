add_executable(test_agent tests/test_agent.cpp)
target_link_libraries(test_agent PRIVATE Nuski::agent nuski_warnings)
target_compile_definitions(test_agent PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_agent COMMAND test_agent)
add_executable(test_agentic_dx tests/test_agentic_dx.cpp)
target_link_libraries(test_agentic_dx PRIVATE Nuski::agent nuski_warnings)
target_compile_definitions(test_agentic_dx PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_agentic_dx COMMAND test_agentic_dx)
add_executable(test_visual_diff tests/test_visual_diff.cpp)
target_link_libraries(test_visual_diff PRIVATE Nuski::agent nuski_warnings)
target_compile_definitions(test_visual_diff PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_visual_diff COMMAND test_visual_diff)
add_executable(test_agent_harness_trace tests/test_agent_harness_trace.cpp)
target_link_libraries(test_agent_harness_trace PRIVATE Nuski::agent nuski_warnings)
target_compile_definitions(test_agent_harness_trace PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_agent_harness_trace COMMAND test_agent_harness_trace)
add_executable(test_live_session tests/test_live_session.cpp)
target_link_libraries(test_live_session PRIVATE Nuski::agent nuski_warnings)
target_compile_definitions(test_live_session PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_live_session COMMAND test_live_session)
if(NUSKI_BUILD_GALLERY)
  add_test(NAME gallery_headless_audit COMMAND nuski_gallery --headless-audit)
  add_test(NAME gallery_audit_matrix COMMAND nuski_gallery --audit-matrix)
endif()
if(Python3_FOUND)
  add_test(NAME api_spec_check
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/check_api_spec.py")
  add_test(NAME test_api_spec_tools
    COMMAND "${Python3_EXECUTABLE}" -m unittest "${CMAKE_SOURCE_DIR}/tests/test_api_spec_tools.py")
  set_tests_properties(test_api_spec_tools PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  add_test(NAME test_scaffold
    COMMAND "${Python3_EXECUTABLE}" -m unittest "${CMAKE_SOURCE_DIR}/tests/test_scaffold.py")
  set_tests_properties(test_scaffold PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
  find_program(NUSKI_GLSLC glslc)
  find_program(NUSKI_SPIRV_VAL spirv-val)
  if(NUSKI_GLSLC AND NUSKI_SPIRV_VAL)
    add_test(NAME shader_spv_check
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/compile_shaders.py" --check)
  endif()
endif()
