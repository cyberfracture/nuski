// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <cstdint>

namespace nuski::window {

enum class SurfaceKind : std::uint8_t {
    Headless = 0,
    Wayland,
    Xcb,
    Win32,
    Cocoa,
};

// Pure opaque POD carrying native OS window/surface handles across module boundaries
// without leaking platform or GPU headers into public includes.
struct NativeSurfaceHandle {
    SurfaceKind kind = SurfaceKind::Headless;
    void* display = nullptr;     // wl_display* | xcb_connection_t* | HINSTANCE | nullptr
    void* surface = nullptr;     // wl_surface* | HWND | NSView*/CAMetalLayer* | nullptr
    std::uint32_t windowId = 0;  // xcb_window_t on X11
    std::uint32_t widthPx = 0;
    std::uint32_t heightPx = 0;
    float scale = 1.0f;
    std::uint32_t scale120 = 120;
};

} // namespace nuski::window
