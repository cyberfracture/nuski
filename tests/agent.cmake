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

add_executable(test_properties tests/test_properties.cpp tests/property_frames.cpp
  tests/property_trace.cpp tests/property_desktop.cpp)
target_link_libraries(test_properties PRIVATE Nuski::agent Nuski::dock nuski_warnings)
target_compile_definitions(test_properties PRIVATE
  NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
foreach(suite IN ITEMS reducer frames trace overlays docking drag windows)
  add_test(NAME property_${suite} COMMAND test_properties ${suite})
  set_property(TEST property_${suite} APPEND PROPERTY LABELS property)
endforeach()

add_test(NAME desktop_trace COMMAND test_properties trace "ttekbcrhtttkbtbcrethcketrtbe")
set_property(TEST desktop_trace APPEND PROPERTY LABELS property)
