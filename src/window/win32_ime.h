// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/window/window.h>

namespace nuski::window::detail {

// Some input methods also deliver the committed UTF-16 units as WM_IME_CHAR
// or WM_CHAR. Track the streams independently within the same native pump.
class ImeResultEcho {
    std::wstring text_;
    std::size_t ime_{}, chars_{};
    std::uint64_t generation_{};

public:
    ~ImeResultEcho() { reset(); }
    bool empty() const { return text_.empty(); }
    void reset() {
        wipeBytes(text_.data(), text_.size() * sizeof(wchar_t));
        text_.clear();
        ime_ = chars_ = 0;
    }
    void expect(std::wstring_view result) {
        reset();
        text_ = result;
        ++generation_;
    }
    std::uint64_t generation() const { return generation_; }
    void expire(std::uint64_t generation) {
        if (generation == generation_) reset();
    }
    bool consumeScalar(std::wstring_view units, bool fromIme) {
        if (empty()) return false;
        auto& index = fromIme ? ime_ : chars_;
        if (!std::wstring_view(text_).substr(index).starts_with(units)) {
            reset();
            return false;
        }
        index += units.size();
        if (ime_ == text_.size() && chars_ == text_.size()) reset();
        return true;
    }
    bool consume(wchar_t unit, bool fromIme) {
        return consumeScalar(std::wstring_view(&unit, 1), fromIme);
    }
};

// One HWND can host many editors. Even an unfinished WM_CHAR pair belongs
// to the editor and revision that received the first UTF-16 unit.
class WinImeState {
    std::optional<TextInputToken> target_;
    bool active_{}, invalid_{};
    wchar_t high_{}, imeHigh_{};

public:
    ImeResultEcho echo;
    const std::optional<TextInputToken>& target() const { return target_; }
    bool active() const { return active_; }
    bool invalid() const { return invalid_; }
    bool sync(std::optional<TextInputToken> next, bool applying);
    bool invalidate();
    void begin();
    void end(bool cancelled);
    void keyDown();
    std::string character(wchar_t unit, bool fromIme);
    TextInputEdit update(std::wstring_view result, std::optional<ImePreeditEvent> preedit) const;
};
} // namespace nuski::window::detail
