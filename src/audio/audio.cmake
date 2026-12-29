# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
list(APPEND NUSKI_AUDIO_SOURCES
  src/audio/wav.cpp
  src/audio/mixer.cpp
  src/audio/engine.cpp)

if(WIN32)
  list(APPEND NUSKI_AUDIO_SOURCES src/audio/backend_win32.cpp)
elseif(APPLE)
  list(APPEND NUSKI_AUDIO_SOURCES src/audio/backend_macos.mm)
  set_source_files_properties(src/audio/backend_macos.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
elseif(UNIX)
  list(APPEND NUSKI_AUDIO_SOURCES src/audio/backend_linux.cpp)
endif()
