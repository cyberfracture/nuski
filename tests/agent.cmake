add_executable(test_agent tests/test_agent.cpp)
target_link_libraries(test_agent PRIVATE Nuski::agent nuski_warnings)
target_compile_definitions(test_agent PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
add_test(NAME test_agent COMMAND test_agent)
if(NUSKI_BUILD_GALLERY)
  add_test(NAME gallery_headless_audit COMMAND nuski_gallery --headless-audit)
  add_test(NAME gallery_audit_matrix COMMAND nuski_gallery --audit-matrix)
endif()
if(Python3_FOUND)
  add_test(NAME api_spec_check
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/check_api_spec.py")
  find_program(NUSKI_GLSLC glslc)
  find_program(NUSKI_SPIRV_VAL spirv-val)
  if(NUSKI_GLSLC AND NUSKI_SPIRV_VAL)
    add_test(NAME shader_spv_check
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/compile_shaders.py" --check)
  endif()
endif()
