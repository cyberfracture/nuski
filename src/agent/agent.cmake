list(APPEND NUSKI_AGENT_SOURCES
  src/agent/agent_bridge.cpp
  src/agent/audits.cpp)

# Keep sanitizer builds of the JSON and widget templates inexpensive. Retain
# debug symbols and all sanitizer instrumentation, including in the consumers.
if(NUSKI_SANITIZERS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
  set_property(SOURCE ${NUSKI_AGENT_SOURCES} src/gallery/main.cpp tests/test_agent.cpp
    APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:RelWithDebInfo>:-Og>")
endif()
