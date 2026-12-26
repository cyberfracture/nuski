add_executable(nuski_gallery src/gallery/main.cpp src/gallery/buttons.cpp)
target_link_libraries(nuski_gallery PRIVATE Nuski::app Nuski::agent nuski_warnings)
target_compile_definitions(nuski_gallery PRIVATE
  NUSKI_VERSION_STRING="${PROJECT_VERSION}"
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")

add_executable(nuski_gallery_apex src/gallery/apex_main.cpp)
target_link_libraries(nuski_gallery_apex PRIVATE
  Nuski::app
  Nuski::agent
  Nuski::i18n
  Nuski::a11y
  Nuski::dock
  Nuski::canvas
  Nuski::pdf
  Nuski::devtools
  Nuski::store
  Nuski::net
  nuski_warnings)
target_compile_definitions(nuski_gallery_apex PRIVATE
  NUSKI_VERSION_STRING="${PROJECT_VERSION}"
  NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")

if(NUSKI_SANITIZERS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
  set_property(SOURCE src/gallery/apex_main.cpp
    APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:RelWithDebInfo>:-Og>")
endif()

add_executable(nuski_settings examples/settings/main.cpp)
target_link_libraries(nuski_settings PRIVATE Nuski::app Nuski::agent nuski_warnings)
