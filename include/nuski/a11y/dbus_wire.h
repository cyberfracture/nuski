// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/core/dbus_wire.h>

namespace nuski::a11y::dbus {
using namespace nuski::core::dbus;

// The AT-SPI bridge also declares this helper directly in the legacy namespace.
inline std::vector<UnixAddress> parseUnixAddresses(std::string_view address) {
    return nuski::core::dbus::parseUnixAddresses(address);
}
} // namespace nuski::a11y::dbus
