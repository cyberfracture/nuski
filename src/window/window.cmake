list(APPEND NUSKI_WINDOW_SOURCES
  src/window/headless.cpp
  src/window/text_input.cpp
  src/window/window_manager.cpp
  src/window/software_presenter.cpp
  src/window/system_theme.cpp)

# The root creates nuski_window after including the source fragments.
function(nuski_link_window_platform)
  if(WIN32)
    target_link_libraries(nuski_window PRIVATE user32 gdi32 imm32 comdlg32 dwmapi advapi32 ole32 shell32)
  elseif(APPLE)
    if(NUSKI_BUILD_TESTS)
      target_compile_definitions(nuski_window PRIVATE NUSKI_TEST_PASTEBOARD)
    endif()
    target_link_libraries(nuski_window PRIVATE "-framework AppKit" "-framework QuartzCore" "-framework CoreGraphics")
  endif()
endfunction()

if(WIN32)
  list(APPEND NUSKI_WINDOW_SOURCES src/window/win32.cpp)
elseif(APPLE)
  list(APPEND NUSKI_WINDOW_SOURCES src/window/macos.mm)
  set_source_files_properties(src/window/macos.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
elseif(UNIX)
  list(APPEND NUSKI_WINDOW_SOURCES src/window/wayland.cpp src/window/xcb.cpp
    src/window/portal_dialog.cpp)
endif()
cmake_language(DEFER CALL nuski_link_window_platform)
