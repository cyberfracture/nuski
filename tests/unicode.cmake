add_executable(test_unicode_bidi tests/test_unicode_bidi.cpp)
target_link_libraries(test_unicode_bidi PRIVATE nuski_gfx nuski_warnings)
add_test(NAME test_unicode_bidi COMMAND test_unicode_bidi)

if(Python3_FOUND)
  add_executable(test_conformance tests/test_conformance.cpp)
  target_link_libraries(test_conformance PRIVATE Nuski::gfx nuski_warnings)
  foreach(suite IN ITEMS bidi grapheme line)
    add_test(NAME unicode_${suite} COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/scripts/unicode_conformance.py"
      $<TARGET_FILE:test_conformance> ${suite})
  endforeach()
endif()
