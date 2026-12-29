# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

# Classify every test added by a fragment, including its platform-specific tests.
function(nuski_test_suite label)
  get_property(previous DIRECTORY PROPERTY TESTS)
  foreach(fragment IN LISTS ARGN)
    include("${CMAKE_CURRENT_SOURCE_DIR}/tests/${fragment}.cmake")
  endforeach()
  get_property(added DIRECTORY PROPERTY TESTS)
  if(previous)
    list(REMOVE_ITEM added ${previous})
  endif()
  if(added)
    set_property(TEST ${added} APPEND PROPERTY LABELS "${label}")
  endif()
endfunction()

nuski_test_suite(core core_runtime core_data store_net editing audio)
nuski_test_suite(graphics gfx_core gfx_font unicode ot_shaper gpu canvas pdf holo)
nuski_test_suite(window window window_manager desktop)
if(NUSKI_DESKTOP_INTEROP AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND Python3_FOUND)
  nuski_test_suite(interop desktop_interop)
endif()
nuski_test_suite(ui foundations ui layout_spring_dsl dock dialogs richtext html)
nuski_test_suite(accessibility semantics i18n a11y)
nuski_test_suite(agent devtools agent)
nuski_test_suite(performance bench)
nuski_test_suite(tooling tooling)
if(NUSKI_BUILD_GALLERY)
  nuski_test_suite(gallery gallery)
endif()
if(NUSKI_IS_TOP_LEVEL AND Python3_FOUND AND NOT CMAKE_CROSSCOMPILING AND NOT NUSKI_SANITIZERS
    AND (CMAKE_BUILD_TYPE STREQUAL "Release" OR
         ((WIN32 OR APPLE) AND CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")))
  nuski_test_suite(release release)
endif()

# A small cross-section for the edit/build/test cycle.
set_property(TEST test_core_runtime gfx_core window test_ui test_semantics test_visual_diff
  APPEND PROPERTY LABELS smoke)
add_custom_target(nuski_smoke DEPENDS
  test_core_runtime test_gfx_core test_window test_ui test_semantics test_visual_diff)
