# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
cmake_minimum_required(VERSION 3.24)
project(Nuski VERSION 1.4.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(NUSKI_NATIVE "Optimize for the build machine CPU" OFF)
option(NUSKI_SANITIZERS "Enable ASan + UBSan + LSan" OFF)
option(NUSKI_REQUIRE_LTO "Require a Release build with interprocedural optimization" OFF)
option(NUSKI_BUILD_TESTS "Build Nuski test suites" ON)
option(NUSKI_DESKTOP_INTEROP "Enable isolated Linux tests with external desktop applications" OFF)
option(NUSKI_BUILD_GALLERY "Build Nuski widget gallery" ON)
option(NUSKI_BUILD_SPIKES "Build Phase 0 platform spikes" OFF)
set(NUSKI_IS_TOP_LEVEL OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(NUSKI_IS_TOP_LEVEL ON)
endif()
option(NUSKI_INSTALL "Install Nuski headers, libraries, and CMake config" ${NUSKI_IS_TOP_LEVEL})

if(APPLE)
  # Let CMake de-duplicate static libraries for Apple's rescanning linker.
  if(POLICY CMP0156)
    cmake_policy(SET CMP0156 NEW)
  endif()
  if(POLICY CMP0179)
    cmake_policy(SET CMP0179 NEW)
  endif()
  enable_language(OBJCXX)
  set(CMAKE_OBJCXX_STANDARD 20)
  set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
endif()

include(CheckIPOSupported)
check_ipo_supported(RESULT nuski_ipo_supported OUTPUT nuski_ipo_error)
# Retain the optimized default, but allow distributors to ship native object
# code for consumers without the build compiler's LTO plugin.
if(NUSKI_IS_TOP_LEVEL AND nuski_ipo_supported AND NOT NUSKI_SANITIZERS AND CMAKE_BUILD_TYPE STREQUAL "Release"
    AND (NOT DEFINED CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE OR CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE))
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
elseif(NUSKI_REQUIRE_LTO)
  message(FATAL_ERROR "Release LTO required for this build. ${nuski_ipo_error}")
endif()

add_library(nuski_warnings INTERFACE)
if(MSVC)
  target_compile_options(nuski_warnings INTERFACE /W4 /utf-8 /permissive-)
else()
  target_compile_options(nuski_warnings INTERFACE -Wall -Wextra -Wpedantic)
  if(CMAKE_COMPILE_WARNING_AS_ERROR AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # GCC can emit additional diagnostics while optimizing the final link.
    target_link_options(nuski_warnings INTERFACE -Werror)
  endif()
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$"
    AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
  # Without LTO, PIC access to thread_local can add the dynamic loader to
  # DT_NEEDED. Prefer TLS descriptors. Older Clang needs the executable model.
  include(CheckCXXCompilerFlag)
  check_cxx_compiler_flag("-mtls-dialect=gnu2" NUSKI_HAS_TLSDESC)
  if(NUSKI_HAS_TLSDESC)
    target_compile_options(nuski_warnings INTERFACE -mtls-dialect=gnu2)
  else()
    target_compile_options(nuski_warnings INTERFACE -ftls-model=initial-exec)
  endif()
endif()
if(NUSKI_NATIVE AND NOT MSVC AND NOT CMAKE_CROSSCOMPILING)
  target_compile_options(nuski_warnings INTERFACE -march=native -mtune=native)
endif()
if(NUSKI_SANITIZERS AND NOT MSVC)
  target_compile_options(nuski_warnings INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(nuski_warnings INTERFACE -fsanitize=address,undefined)
endif()

include(CTest)

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_FOUND AND NUSKI_IS_TOP_LEVEL)
  set(nuski_lint_py_default "${Python3_EXECUTABLE}")
  if(EXISTS "${CMAKE_SOURCE_DIR}/build/lint-venv/bin/python")
    set(nuski_lint_py_default "${CMAKE_SOURCE_DIR}/build/lint-venv/bin/python")
  endif()
  set(NUSKI_LINT_PYTHON "${nuski_lint_py_default}" CACHE FILEPATH "Python interpreter with lizard==1.24.1")
  add_custom_target(complexity-lint
    COMMAND "${NUSKI_LINT_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/lint_complexity.py"
      --json "${CMAKE_BINARY_DIR}/complexity.json"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    COMMENT "Checking Nuski cyclomatic complexity (maximum 10 per function)"
    VERBATIM)
endif()

# Modular vertical slice fragments (zero-conflict parallel worktree assembly)
set(NUSKI_CORE_SOURCES "")
set(NUSKI_GFX_SOURCES "")
set(NUSKI_WINDOW_SOURCES "")
set(NUSKI_GPU_SOURCES "")
set(NUSKI_UI_SOURCES "")
set(NUSKI_AGENT_SOURCES "")
set(NUSKI_I18N_SOURCES "")
set(NUSKI_A11Y_SOURCES "")
set(NUSKI_DESKTOP_SOURCES "")
set(NUSKI_DOCK_SOURCES "")
set(NUSKI_CANVAS_SOURCES "")
set(NUSKI_PDF_SOURCES "")
set(NUSKI_RICHTEXT_SOURCES "")
set(NUSKI_HTML_SOURCES "")
set(NUSKI_DEVTOOLS_SOURCES "")
set(NUSKI_STORE_SOURCES "")
set(NUSKI_DIALOGS_SOURCES "")
set(NUSKI_NET_SOURCES "")
set(NUSKI_AUDIO_SOURCES "")
set(NUSKI_HOLO_SOURCES "")

foreach(frag
  src/core/runtime.cmake
  src/core/data.cmake
  src/gfx/core.cmake
  src/gfx/font.cmake
  src/gfx/unicode.cmake
  src/gfx/ot_shaper.cmake
  src/window/window.cmake
  src/gpu/gpu.cmake
  src/ui/ui.cmake
  src/agent/agent.cmake
  src/i18n/i18n.cmake
  src/a11y/a11y.cmake
  src/desktop/desktop.cmake
  src/dock/dock.cmake
  src/canvas/canvas.cmake
  src/pdf/pdf.cmake
  src/richtext/richtext.cmake
  src/html/html.cmake
  src/devtools/devtools.cmake
  src/store/store.cmake
  src/dialogs/dialogs.cmake
  src/net/net.cmake
  src/audio/audio.cmake
  src/holo/holo.cmake)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${frag}")
    include("${CMAKE_CURRENT_SOURCE_DIR}/${frag}")
  endif()
endforeach()

set(NUSKI_EXPORT_TARGETS "")

if(NUSKI_CORE_SOURCES)
  add_library(nuski_core STATIC ${NUSKI_CORE_SOURCES})
  add_library(Nuski::core ALIAS nuski_core)
  set_target_properties(nuski_core PROPERTIES EXPORT_NAME core)
  list(APPEND NUSKI_EXPORT_TARGETS nuski_core)
  target_include_directories(nuski_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
  target_compile_features(nuski_core PUBLIC cxx_std_20)
  target_link_libraries(nuski_core PRIVATE $<BUILD_INTERFACE:nuski_warnings>)
  if(WIN32)
    target_link_libraries(nuski_core PUBLIC ws2_32 advapi32 shell32 PRIVATE bcrypt)
  elseif(APPLE)
    target_link_libraries(nuski_core PUBLIC "-framework CoreFoundation" "-framework Foundation")
  else()
    target_link_libraries(nuski_core PUBLIC pthread dl m)
  endif()
endif()

if(NUSKI_GFX_SOURCES)
  add_library(nuski_gfx STATIC ${NUSKI_GFX_SOURCES})
  add_library(Nuski::gfx ALIAS nuski_gfx)
  set_target_properties(nuski_gfx PROPERTIES EXPORT_NAME gfx)
  list(APPEND NUSKI_EXPORT_TARGETS nuski_gfx)
  target_include_directories(nuski_gfx PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
  target_link_libraries(nuski_gfx PRIVATE $<BUILD_INTERFACE:nuski_warnings>)
  if(TARGET nuski_core)
    target_link_libraries(nuski_gfx PUBLIC nuski_core)
  endif()
  if(UNIX AND NOT APPLE)
    target_link_libraries(nuski_gfx PUBLIC m)
  endif()
endif()

if(NUSKI_WINDOW_SOURCES)
  add_library(nuski_window STATIC ${NUSKI_WINDOW_SOURCES})
  add_library(Nuski::window ALIAS nuski_window)
  set_target_properties(nuski_window PROPERTIES EXPORT_NAME window)
  list(APPEND NUSKI_EXPORT_TARGETS nuski_window)
  target_include_directories(nuski_window PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
  target_link_libraries(nuski_window PRIVATE $<BUILD_INTERFACE:nuski_warnings>)
  target_link_libraries(nuski_window PUBLIC nuski_core nuski_gfx)
else()
  add_library(nuski_window INTERFACE)
  add_library(Nuski::window ALIAS nuski_window)
  set_target_properties(nuski_window PROPERTIES EXPORT_NAME window)
  list(APPEND NUSKI_EXPORT_TARGETS nuski_window)
  target_include_directories(nuski_window INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
  target_link_libraries(nuski_window INTERFACE nuski_core nuski_gfx)
endif()

if(NUSKI_GPU_SOURCES)
  add_library(nuski_gpu STATIC ${NUSKI_GPU_SOURCES})
  add_library(Nuski::gpu ALIAS nuski_gpu)
  set_target_properties(nuski_gpu PROPERTIES EXPORT_NAME gpu)
  list(APPEND NUSKI_EXPORT_TARGETS nuski_gpu)
  target_include_directories(nuski_gpu PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
  target_link_libraries(nuski_gpu PRIVATE $<BUILD_INTERFACE:nuski_warnings>)
  target_link_libraries(nuski_gpu PUBLIC nuski_gfx nuski_window)
endif()

if(NUSKI_UI_SOURCES)
  add_library(nuski_ui STATIC ${NUSKI_UI_SOURCES})
  add_library(Nuski::ui ALIAS nuski_ui)
  set_target_properties(nuski_ui PROPERTIES EXPORT_NAME ui)
  list(APPEND NUSKI_EXPORT_TARGETS nuski_ui)
  target_include_directories(nuski_ui PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
  target_link_libraries(nuski_ui PRIVATE $<BUILD_INTERFACE:nuski_warnings>)
  target_link_libraries(nuski_ui PUBLIC nuski_gfx nuski_window)
endif()

if(NUSKI_AGENT_SOURCES)
  add_library(nuski_agent STATIC ${NUSKI_AGENT_SOURCES})
  add_library(Nuski::agent ALIAS nuski_agent)
  set_target_properties(nuski_agent PROPERTIES EXPORT_NAME agent)
  list(APPEND NUSKI_EXPORT_TARGETS nuski_agent)
  target_include_directories(nuski_agent PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
  target_link_libraries(nuski_agent PRIVATE $<BUILD_INTERFACE:nuski_warnings>)
  target_link_libraries(nuski_agent PUBLIC nuski_ui nuski_gfx)
endif()

function(nuski_add_optional_module target_name export_name sources_var)
  if(${sources_var})
    add_library(${target_name} STATIC ${${sources_var}})
    add_library(Nuski::${export_name} ALIAS ${target_name})
    set_target_properties(${target_name} PROPERTIES EXPORT_NAME ${export_name})
    set(updated_exports ${NUSKI_EXPORT_TARGETS} ${target_name})
    set(NUSKI_EXPORT_TARGETS ${updated_exports} PARENT_SCOPE)
    target_include_directories(${target_name} PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
      $<INSTALL_INTERFACE:include>)
    target_link_libraries(${target_name} PRIVATE $<BUILD_INTERFACE:nuski_warnings>)
    if(ARGN)
      target_link_libraries(${target_name} PUBLIC ${ARGN})
    endif()
  endif()
endfunction()

nuski_add_optional_module(nuski_i18n i18n NUSKI_I18N_SOURCES nuski_core)
nuski_add_optional_module(nuski_a11y a11y NUSKI_A11Y_SOURCES nuski_ui nuski_core)
nuski_add_optional_module(nuski_desktop desktop NUSKI_DESKTOP_SOURCES nuski_core nuski_gfx)
if(TARGET nuski_desktop)
  if(APPLE)
    target_link_libraries(nuski_desktop PRIVATE "-framework AppKit")
  elseif(WIN32)
    target_link_libraries(nuski_desktop PRIVATE shell32 user32 gdi32)
  endif()
endif()
nuski_add_optional_module(nuski_dock dock NUSKI_DOCK_SOURCES nuski_ui nuski_window)
nuski_add_optional_module(nuski_canvas canvas NUSKI_CANVAS_SOURCES nuski_ui nuski_gfx)
nuski_add_optional_module(nuski_pdf pdf NUSKI_PDF_SOURCES nuski_gfx nuski_core)
nuski_add_optional_module(nuski_richtext richtext NUSKI_RICHTEXT_SOURCES nuski_ui nuski_gfx nuski_pdf)
nuski_add_optional_module(nuski_html html NUSKI_HTML_SOURCES nuski_richtext nuski_core)
nuski_add_optional_module(nuski_devtools devtools NUSKI_DEVTOOLS_SOURCES nuski_agent nuski_ui)
set(NUSKI_EDITING_SOURCES src/editing/text.cpp)
nuski_add_optional_module(nuski_editing editing NUSKI_EDITING_SOURCES nuski_core)
nuski_add_optional_module(nuski_store store NUSKI_STORE_SOURCES nuski_core)
nuski_add_optional_module(nuski_dialogs dialogs NUSKI_DIALOGS_SOURCES nuski_ui)
nuski_add_optional_module(nuski_net net NUSKI_NET_SOURCES nuski_core)
nuski_add_optional_module(nuski_audio audio NUSKI_AUDIO_SOURCES nuski_core)
if(TARGET nuski_audio)
  if(APPLE)
    target_link_libraries(nuski_audio PRIVATE "-framework AudioToolbox")
  elseif(WIN32)
    target_link_libraries(nuski_audio PRIVATE winmm)
  endif()
endif()
nuski_add_optional_module(nuski_holo holo NUSKI_HOLO_SOURCES nuski_ui nuski_gfx)
set(NUSKI_APP_SOURCES src/app/application.cpp)
nuski_add_optional_module(nuski_app app NUSKI_APP_SOURCES nuski_ui nuski_gpu nuski_a11y)

if(NUSKI_INSTALL AND NUSKI_EXPORT_TARGETS)
  include(GNUInstallDirs)
  include(CMakePackageConfigHelpers)
  string(TOUPPER "${CMAKE_BUILD_TYPE}" nuski_sdk_config)
  get_target_property(nuski_sdk_ipo nuski_core INTERPROCEDURAL_OPTIMIZATION_${nuski_sdk_config})
  if(NOT nuski_sdk_ipo)
    set(nuski_sdk_ipo OFF)
  endif()
  set(NUSKI_SDK_COMPILER_ID "${CMAKE_CXX_COMPILER_ID}")
  set(NUSKI_SDK_COMPILER_VERSION "${CMAKE_CXX_COMPILER_VERSION}")
  if(APPLE AND CMAKE_OSX_ARCHITECTURES)
    set(NUSKI_SDK_ARCH "${CMAKE_OSX_ARCHITECTURES}")
  elseif(MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID)
    set(NUSKI_SDK_ARCH "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}")
  else()
    set(NUSKI_SDK_ARCH "${CMAKE_SYSTEM_PROCESSOR}")
  endif()
  set(NUSKI_SDK_LTO "${nuski_sdk_ipo}")
  set(NUSKI_SDK_CONFIG "${CMAKE_BUILD_TYPE}")
  if(NOT NUSKI_SDK_CONFIG)
    set(NUSKI_SDK_CONFIG "Release")
  endif()
  set(NUSKI_SDK_MSVC_CRT "")
  set(nuski_check_dir "${CMAKE_CURRENT_BINARY_DIR}")
  set(nuski_metadata_condition 1)
  set(nuski_metadata_config "${CMAKE_BUILD_TYPE}")
  if(MSVC)
    # Evaluate the target's runtime selector at generate time, including /MT[d].
    get_target_property(NUSKI_SDK_MSVC_CRT nuski_core MSVC_RUNTIME_LIBRARY)
    if(NOT NUSKI_SDK_MSVC_CRT)
      set(NUSKI_SDK_MSVC_CRT "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    endif()
    if(CMAKE_CONFIGURATION_TYPES)
      # The packaging manifest describes one configuration. Install a matching
      # compiler guard even when cmake --install selects a different one.
      if(NOT NUSKI_SDK_CONFIG IN_LIST CMAKE_CONFIGURATION_TYPES)
        list(GET CMAKE_CONFIGURATION_TYPES 0 NUSKI_SDK_CONFIG)
      endif()
      set(nuski_metadata_condition "$<CONFIG:${NUSKI_SDK_CONFIG}>")
      set(nuski_metadata_config "$<CONFIG>")
      set(NUSKI_SDK_CONFIG "$<CONFIG>")
      string(APPEND nuski_check_dir "/$<CONFIG>")
    endif()
  endif()
  if(MSVC OR WIN32)
    set(NUSKI_SDK_STDLIB "msvc-stl")
  elseif(APPLE OR CMAKE_CXX_FLAGS MATCHES "-stdlib=libc\\+\\+")
    set(NUSKI_SDK_STDLIB "libc++")
  else()
    set(NUSKI_SDK_STDLIB "libstdc++")
  endif()
  string(CONCAT nuski_sdk_json
    "{\"version\":\"${PROJECT_VERSION}\",\"configuration\":\"${nuski_metadata_config}\","
    "\"compiler\":\"${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}\","
    "\"lto\":\"${nuski_sdk_ipo}\",\"tests\":\"${NUSKI_BUILD_TESTS}\","
    "\"gallery\":\"${NUSKI_BUILD_GALLERY}\","
    "\"toolchain\":{\"compilerId\":\"${NUSKI_SDK_COMPILER_ID}\","
    "\"compilerVersion\":\"${NUSKI_SDK_COMPILER_VERSION}\","
    "\"stdlib\":\"${NUSKI_SDK_STDLIB}\",\"msvcRuntime\":\"${NUSKI_SDK_MSVC_CRT}\","
    "\"os\":\"${CMAKE_SYSTEM_NAME}\",\"arch\":\"${NUSKI_SDK_ARCH}\","
    "\"macosDeploymentTarget\":\"${CMAKE_OSX_DEPLOYMENT_TARGET}\"}}\n")
  file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/nuski-sdk.json"
    CONTENT "${nuski_sdk_json}" CONDITION "${nuski_metadata_condition}" TARGET nuski_core)
  install(TARGETS ${NUSKI_EXPORT_TARGETS}
    EXPORT NuskiTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
  install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/scripts/qt_migration.py"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/nuski/scripts")
  install(EXPORT NuskiTargets
    FILE NuskiTargets.cmake
    NAMESPACE Nuski::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Nuski")
  configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/NuskiConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/NuskiConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Nuski")
  configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/NuskiCompilerCheck.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/NuskiCompilerCheck.cmake.gen"
    @ONLY)
  file(GENERATE OUTPUT "${nuski_check_dir}/NuskiCompilerCheck.cmake"
    INPUT "${CMAKE_CURRENT_BINARY_DIR}/NuskiCompilerCheck.cmake.gen" TARGET nuski_core)
  write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/NuskiConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion)
  install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/NuskiConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/NuskiConfigVersion.cmake"
    "${nuski_check_dir}/NuskiCompilerCheck.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Nuski")
  install(FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSING.md"
    "${CMAKE_CURRENT_SOURCE_DIR}/COMMERCIAL-LICENSE.md"
    "${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/Nuski")
  install(FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/legal/COMMERCIAL-EULA.md"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/Nuski/legal")
  install(FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSES/GPL-3.0-only.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSES/MIT.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSES/MIT-0.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSES/Unicode-3.0.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSES/LicenseRef-Nuski-Commercial.txt"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/Nuski/LICENSES")
endif()

if(NUSKI_BUILD_GALLERY AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/gallery/gallery.cmake")
  include("${CMAKE_CURRENT_SOURCE_DIR}/src/gallery/gallery.cmake")
endif()

if(NUSKI_BUILD_TESTS)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/minimal_size_probe.cpp" AND TARGET nuski_ui AND TARGET nuski_gpu)
    add_executable(nuski_minimal tests/minimal_size_probe.cpp)
    target_link_libraries(nuski_minimal PRIVATE Nuski::ui Nuski::gpu nuski_warnings)
    target_compile_definitions(nuski_minimal PRIVATE
      NUSKI_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
  endif()
  include(tests/suites.cmake)
endif()

if(NUSKI_BUILD_SPIKES AND UNIX AND NOT APPLE)
  add_executable(bench_wayland_spike tests/bench_wayland_spike.cpp)
  target_link_libraries(bench_wayland_spike PRIVATE nuski_warnings dl m pthread)
  target_compile_definitions(bench_wayland_spike PRIVATE
    NUSKI_TEST_FONT="${CMAKE_SOURCE_DIR}/tests/fixtures/test_sans.ttf")
endif()
