# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
list(APPEND NUSKI_A11Y_SOURCES
  src/a11y/uia_bridge.cpp
  src/a11y/platform_a11y.cpp)

function(nuski_link_a11y)
  # The optional-module macro can skip ARGN. UI already exports core transitively.
  get_target_property(dependencies nuski_a11y LINK_LIBRARIES)
  if(NOT "nuski_ui" IN_LIST dependencies)
    target_link_libraries(nuski_a11y PUBLIC nuski_ui)
  endif()
  if(WIN32)
    target_link_libraries(nuski_a11y PRIVATE uiautomationcore oleaut32 ole32 user32)
  elseif(APPLE)
    target_link_libraries(nuski_a11y PRIVATE "-framework AppKit")
  endif()
endfunction()

if(APPLE)
  list(APPEND NUSKI_A11Y_SOURCES src/a11y/ns_bridge.mm)
  set_source_files_properties(src/a11y/ns_bridge.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  list(APPEND NUSKI_A11Y_SOURCES src/a11y/atspi_bridge.cpp)
endif()
cmake_language(DEFER CALL nuski_link_a11y)
