list(APPEND NUSKI_AGENT_SOURCES
  src/agent/agent_bridge.cpp
  src/agent/bridge_v2.cpp
  src/agent/visual_diff.cpp
  src/agent/trace_runner.cpp
  src/agent/live_session.cpp
  src/agent/audits.cpp)

# Keep sanitizer builds of the JSON and widget templates inexpensive. Retain
# debug symbols and all sanitizer instrumentation, including in the consumers.
if(NUSKI_SANITIZERS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
  set_property(SOURCE ${NUSKI_AGENT_SOURCES} src/gallery/main.cpp tests/test_agent.cpp tests/test_agentic_dx.cpp tests/test_visual_diff.cpp tests/test_agent_harness_trace.cpp tests/test_live_session.cpp
    APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:RelWithDebInfo>:-Og>")
endif()
