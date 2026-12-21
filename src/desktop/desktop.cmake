# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
list(APPEND NUSKI_DESKTOP_SOURCES
  src/desktop/dbus_session.cpp
  src/desktop/notification.cpp
  src/desktop/open_external.cpp
  src/desktop/tray.cpp)
if(APPLE)
  list(APPEND NUSKI_DESKTOP_SOURCES src/desktop/tray_macos.mm)
  set_source_files_properties(src/desktop/tray_macos.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
endif()
