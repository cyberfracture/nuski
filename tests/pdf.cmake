if(TARGET nuski_pdf)
  add_executable(test_pdf tests/test_pdf.cpp)
  target_link_libraries(test_pdf PRIVATE Nuski::pdf nuski_warnings)
  target_compile_definitions(test_pdf PRIVATE
    NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_pdf COMMAND test_pdf)
endif()
