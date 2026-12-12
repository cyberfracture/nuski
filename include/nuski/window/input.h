#pragma once

#include <cstdint>
#include <string>
#include <variant>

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
};

enum class CursorShape : std::uint8_t {
    Default = 0,
    Pointer,
    Text,
    Grab,
    Grabbing,
    ResizeEW,
    ResizeNS,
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

} // namespace nuski::window
