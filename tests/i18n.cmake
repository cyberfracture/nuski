if(TARGET nuski_i18n AND TARGET nuski_ui AND TARGET nuski_gfx AND TARGET nuski_core)
  add_executable(test_i18n_rtl tests/test_i18n_rtl.cpp)
  target_link_libraries(test_i18n_rtl PRIVATE Nuski::i18n Nuski::ui Nuski::gfx Nuski::core nuski_warnings)
  target_compile_definitions(test_i18n_rtl PRIVATE
    NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  add_test(NAME test_i18n_rtl COMMAND test_i18n_rtl)
endif()
