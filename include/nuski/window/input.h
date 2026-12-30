// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/theme.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nuski::window {

enum class Key : std::uint16_t {
    Unknown = 0,
    Escape,
    Return,
    Tab,
    Backspace,
    Delete,
    Space,
    Left,
    Right,
    Up,
    Down,
    Home,
    End,
    PageUp,
    PageDown,
    A, B, C, D, E, F, G, H, I, J, K, L, M,
    N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
    Digit0, Digit1, Digit2, Digit3, Digit4,
    Digit5, Digit6, Digit7, Digit8, Digit9,
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    Grave, Minus, Equal, LeftBracket, RightBracket, Backslash,
    Semicolon, Apostrophe, Comma, Period, Slash,
    Insert, CapsLock, NumLock, ScrollLock, Pause, PrintScreen, Menu,
    Kp0, Kp1, Kp2, Kp3, Kp4, Kp5, Kp6, Kp7, Kp8, Kp9,
    KpEnter, KpAdd, KpSubtract, KpMultiply, KpDivide, KpDecimal,
    LeftShift, RightShift, LeftCtrl, RightCtrl, LeftAlt, RightAlt, LeftSuper, RightSuper,
    MediaPlayPause, MediaStop, MediaNext, MediaPrev, VolumeUp, VolumeDown, VolumeMute,
};

enum Modifier : std::uint8_t {
    ModNone  = 0,
    ModShift = 1u << 0,
    ModCtrl  = 1u << 1,
    ModAlt   = 1u << 2,
    ModSuper = 1u << 3,
};

enum class MouseButton : std::uint8_t {
    None = 0,
    Left,
    Right,
    Middle,
    X1,
    X2,
};

enum class CursorShape : std::uint8_t {
    Default = 0,
    Pointer,
    Text,
    Grab,
    Grabbing,
    ResizeEW,
    ResizeNS,
    NoDrop,
    Copy,
    Move,
    Wait,
    Crosshair,
    ResizeNESW,
    ResizeNWSE,
    Hidden,
};

struct PointerMoveEvent {
    float x = 0.0f;
    float y = 0.0f;
    std::uint8_t mods = ModNone;
};

struct PointerButtonEvent {
    float x = 0.0f;
    float y = 0.0f;
    MouseButton button = MouseButton::Left;
    bool pressed = false;
    std::uint8_t mods = ModNone;
    std::uint8_t clickCount = 1;
};

// Cross-platform wheel/scroll convention unified across Wayland, XCB, Win32, and macOS:
//   deltaY > 0: scroll down / wheel rolled toward user (zoom out, step down).
//   deltaY < 0: scroll up   / wheel rolled away from user (zoom in, step up).
//   deltaX > 0: scroll right; deltaX < 0: scroll left.
struct ScrollEvent {
    float x = 0.0f;
    float y = 0.0f;
    float deltaX = 0.0f;
    float deltaY = 0.0f;
    std::uint8_t mods = ModNone;
};

struct KeyEvent {
    Key key = Key::Unknown;
    std::uint32_t scancode = 0;
    bool pressed = false;
    bool repeat = false;
    std::uint8_t mods = ModNone;
    std::string text; // UTF-8 committed text for printable key presses
    std::uint32_t keysym = 0;
    std::uint32_t baseKeysym = 0; // Level zero of the active layout
};

struct TextInputEvent {
    std::string text;
};

struct ImePreeditEvent {
    std::string text;
    std::uint32_t cursorStart = 0;
    std::uint32_t cursorEnd = 0;
};

struct ResizeEvent {
    std::uint32_t logicalWidth = 0;
    std::uint32_t logicalHeight = 0;
    std::uint32_t physicalWidth = 0;
    std::uint32_t physicalHeight = 0;
    float scale = 1.0f;
};

struct FocusEvent {
    bool focused = false;
};

struct CloseEvent {};

struct PaintEvent {};

using InputEvent = std::variant<
    PointerMoveEvent,
    PointerButtonEvent,
    ScrollEvent,
    KeyEvent,
    TextInputEvent,
    ImePreeditEvent,
    ResizeEvent,
    FocusEvent,
    CloseEvent,
    PaintEvent>;

static_assert(std::variant_size_v<InputEvent> == 10);

struct PointerLeaveEvent {};

struct WindowStateEvent {
    bool minimized = false;
    bool maximized = false;
    bool fullscreen = false;
};

struct ThemeChangedEvent {
    bool dark = false;
    std::optional<nuski::SystemPalette> palette{};
};

struct FileDropEvent {
    float x = 0.0f;
    float y = 0.0f;
    std::vector<std::string> paths;
};

enum class DragAction : std::uint8_t { None = 0, Copy = 1, Move = 2, Link = 4 };

constexpr DragAction operator|(DragAction a, DragAction b) noexcept {
    return DragAction(std::uint8_t(a) | std::uint8_t(b));
}
constexpr DragAction operator&(DragAction a, DragAction b) noexcept {
    return DragAction(std::uint8_t(a) & std::uint8_t(b));
}
constexpr DragAction& operator|=(DragAction& a, DragAction b) noexcept {
    return a = a | b;
}
constexpr bool hasAction(DragAction mask, DragAction action) noexcept {
    return action != DragAction::None && (mask & action) == action;
}

struct ClipboardMimeData {
    struct Entry {
        std::string mimeType;
        std::vector<std::uint8_t> bytes;
        bool operator==(const Entry&) const = default;
    };
    static constexpr std::size_t kMaxBytes = 16u * 1024u * 1024u;
    static constexpr std::size_t kMaxFormats = 64;
    std::vector<Entry> entries;
    bool valid() const noexcept;
    bool operator==(const ClipboardMimeData&) const = default;
};

enum class DragOutcome { DropPerformed, Finished, Cancelled };

struct OutboundDragRequest {
    using Result = std::optional<std::vector<std::uint8_t>>;
    using Completion = std::function<void(Result)>;
    using Provider = std::function<void(std::string_view, Completion)>;

    ClipboardMimeData immediate{};
    std::vector<std::string> deferredFormats{};
    DragAction allowedActions{DragAction::Copy};
    // MIME is borrowed during this call. Complete once per request, from any thread.
    Provider provideDeferred{};
    // On the window thread. DropPerformed is nonterminal.
    std::function<void(DragOutcome)> onFinished{};
    // The initiating widget handles drops on its own surface through pointer events.
    bool localPointerEvents{};
};

// Drive paths use the file:///C:/ form. Network shares are outside this local API.
inline bool localDrivePath(std::string_view path) {
    if (path.size() < 3 || path[1] != ':') return false;
    const char c = path.front();
    const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    return letter && (path[2] == '/' || path[2] == '\\');
}

namespace detail {
inline void appendUriPath(std::string& result, std::string_view path, bool drive) {
    constexpr std::string_view literal =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~/";
    constexpr char hex[] = "0123456789ABCDEF";
    for (char ch : path) {
        if (drive && ch == '\\') ch = '/';
        const auto byte = static_cast<unsigned char>(ch);
        if (literal.find(ch) != literal.npos) result += ch;
        else {
            result += '%';
            result += hex[static_cast<std::size_t>(byte >> 4U)];
            result += hex[static_cast<std::size_t>(byte & 15U)];
        }
    }
}
} // namespace detail

// RFC 2483 text/uri-list of absolute local paths, encoded byte by byte.
inline std::optional<std::string> encodeUriList(std::span<const std::string_view> paths) {
    if (paths.empty()) return std::nullopt;
    std::string result;
    for (auto path : paths) {
        const bool drive = localDrivePath(path);
        if (!drive && !path.starts_with('/')) return std::nullopt;
        if (path.find_first_of("\0\r\n", 0, 3) != path.npos) return std::nullopt;
        result += "file://";
        if (drive) {
            result += '/';
            result += path.substr(0, 2);
            path.remove_prefix(2);
        }
        detail::appendUriPath(result, path, drive);
        result += "\r\n";
    }
    return result;
}

// Drag feedback is synchronous. Pointers are borrowed only during dispatch.
// Select one offered action and MIME type, or choose None to reject.
struct DragEnterEvent {
    float x{}, y{};
    std::vector<std::string> mimeTypes;
    DragAction allowedActions{};
    DragAction* chosenAction{};
    std::string* chosenMime{};
};

struct DragMoveEvent {
    float x{}, y{};
    std::vector<std::string> mimeTypes;
    DragAction allowedActions{};
    DragAction* chosenAction{};
    std::string* chosenMime{};
};

struct DragLeaveEvent {};

struct DragDropEvent {
    float x{}, y{};
    ClipboardMimeData payload;
    DragAction allowedActions{};
    DragAction* chosenAction{};
};

using PlatformEvent = std::variant<
    PointerLeaveEvent,
    WindowStateEvent,
    ThemeChangedEvent,
    FileDropEvent,
    DragEnterEvent,
    DragMoveEvent,
    DragLeaveEvent,
    DragDropEvent>;

struct MultiClickTracker {
    static constexpr std::int64_t kMaxIntervalMs = 400;
    static constexpr float kMaxDistancePx = 4.0f;
    static constexpr std::uint8_t kMaxCount = 3;

    std::uint8_t recordPress(MouseButton button, float x, float y, std::int64_t timeMs) noexcept {
        const float dx = x - lastX_;
        const float dy = y - lastY_;
        const std::int64_t dt = timeMs - lastTimeMs_;
        const bool consecutive = hasLast_ && button == lastButton_ &&
                                 dt >= 0 && dt <= kMaxIntervalMs &&
                                 (dx * dx + dy * dy) <= kMaxDistancePx * kMaxDistancePx;
        count_ = consecutive && count_ < kMaxCount ? static_cast<std::uint8_t>(count_ + 1)
                                                   : std::uint8_t{1};
        lastButton_ = button;
        lastX_ = x;
        lastY_ = y;
        lastTimeMs_ = timeMs;
        hasLast_ = true;
        return count_;
    }

    void reset() noexcept {
        hasLast_ = false;
        count_ = 0;
    }

private:
    MouseButton lastButton_ = MouseButton::None;
    float lastX_ = 0.0f;
    float lastY_ = 0.0f;
    std::int64_t lastTimeMs_ = 0;
    std::uint8_t count_ = 0;
    bool hasLast_ = false;
};

} // namespace nuski::window
