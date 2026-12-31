# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
# A separate project. No target here links to Nuski or enters the SDK.
cmake_minimum_required(VERSION 3.24)
project(NuskiBenchmarkPeers LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
include(CheckIPOSupported)
check_ipo_supported(RESULT have_ipo)
if(have_ipo)
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
endif()
option(WITH_QT "Benchmark QPainter on QImage" OFF)
option(WITH_IMGUI "Benchmark Dear ImGui with the opaque quad CPU backend" OFF)
if(WITH_QT)
  find_package(Qt6 6.2 REQUIRED COMPONENTS Gui)
  add_executable(compare-qt qt.cpp)
  target_link_libraries(compare-qt PRIVATE Qt6::Gui)
  if(WIN32)
    add_custom_command(TARGET compare-qt POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:compare-qt>
        $<TARGET_FILE_DIR:compare-qt> COMMAND_EXPAND_LISTS)
  endif()
endif()
if(WITH_IMGUI)
  include(FetchContent)
  FetchContent_Declare(imgui
    URL https://codeload.github.com/ocornut/imgui/tar.gz/refs/tags/v1.93.1
    URL_HASH SHA256=ab054563b427b32d3096a1bd975813d355aaabecfeb537f13cfda9d1dedfe2af
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(imgui)
  add_executable(compare-imgui imgui.cpp
    ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp ${imgui_SOURCE_DIR}/imgui_widgets.cpp)
  target_include_directories(compare-imgui PRIVATE ${imgui_SOURCE_DIR})
endif()

option(DESKTOP "Build interactive probes with real window-system backends" OFF)
if(DESKTOP AND WITH_QT)
  find_package(Qt6 6.2 REQUIRED COMPONENTS Quick)
  add_executable(desktop-qt desktop_qt.cpp)
  target_link_libraries(desktop-qt PRIVATE Qt6::Quick)
  if(WIN32)
    target_link_libraries(desktop-qt PRIVATE dxgi)
    add_custom_command(TARGET desktop-qt POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:desktop-qt>
        $<TARGET_FILE_DIR:desktop-qt>
      COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:desktop-qt>/platforms
      COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::QWindowsIntegrationPlugin>
        $<TARGET_FILE_DIR:desktop-qt>/platforms COMMAND_EXPAND_LISTS)
  endif()
endif()
if(DESKTOP AND WITH_IMGUI)
  if(APPLE AND NUSKI_METAL_PROBE)
    enable_language(C OBJC OBJCXX)
  endif()
  find_package(OpenGL REQUIRED)
  find_package(glfw3 3.4 QUIET)
  if(NOT TARGET glfw)
    set(GLFW_BUILD_EXAMPLES OFF)
    set(GLFW_BUILD_TESTS OFF)
    set(GLFW_BUILD_DOCS OFF)
    set(GLFW_INSTALL OFF)
    FetchContent_Declare(glfw
      URL https://codeload.github.com/glfw/glfw/tar.gz/refs/tags/3.4
      URL_HASH SHA256=c038d34200234d071fae9345bc455e4a8f2f544ab60150765d7704e08f3dac01
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(glfw)
  endif()
  add_executable(desktop-imgui desktop_imgui.cpp
    ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
  target_include_directories(desktop-imgui PRIVATE ${imgui_SOURCE_DIR})
  target_link_libraries(desktop-imgui PRIVATE glfw OpenGL::GL ${CMAKE_DL_LIBS})
endif()

if(APPLE AND DESKTOP AND WITH_IMGUI AND NUSKI_METAL_PROBE)
  add_executable(desktop-imgui-metal ../metal/imgui.mm
    ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_metal.mm)
  target_include_directories(desktop-imgui-metal PRIVATE ${imgui_SOURCE_DIR})
  target_link_libraries(desktop-imgui-metal PRIVATE glfw "-framework AppKit" "-framework Metal"
    "-framework QuartzCore" "-framework MetalKit")
  target_compile_options(desktop-imgui-metal PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
  set_target_properties(desktop-imgui-metal PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
endif()
