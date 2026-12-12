add_executable(nuski_gallery src/gallery/main.cpp)
target_link_libraries(nuski_gallery PRIVATE Nuski::ui Nuski::gpu Nuski::agent nuski_warnings)
target_compile_definitions(nuski_gallery PRIVATE
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
