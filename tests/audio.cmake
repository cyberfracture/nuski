# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
add_executable(test_audio tests/test_audio.cpp)
target_link_libraries(test_audio PRIVATE Nuski::audio nuski_warnings)
add_test(NAME test_audio COMMAND test_audio)
set_tests_properties(test_audio PROPERTIES ENVIRONMENT "NUSKI_AUDIO_BACKEND=null")
