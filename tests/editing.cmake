# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
add_executable(test_editing tests/test_editing.cpp)
target_link_libraries(test_editing PRIVATE Nuski::editing nuski_warnings)
add_test(NAME test_editing COMMAND test_editing)
