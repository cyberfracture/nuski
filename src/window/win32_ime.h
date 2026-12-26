// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/window/window.h>

namespace nuski::window::detail {

// Some input methods also deliver the committed UTF-16 units as WM_IME_CHAR
// or WM_CHAR. Track the two streams independently only until the next key.
class ImeResultEcho {
    std::wstring text_;
    std::size_t ime_{}, chars_{};

public:
    ~ImeResultEcho() { reset(); }
    void reset() {
        wipeBytes(text_.data(), text_.size() * sizeof(wchar_t));
        text_.clear();
        ime_ = chars_ = 0;
    }
    void expect(std::wstring_view result) {
        reset();
        text_ = result;
    }
    bool consume(wchar_t unit, bool fromIme) {
        auto& index = fromIme ? ime_ : chars_;
        if (index == text_.size()) return false;
        if (text_[index] != unit) {
            reset();
            return false;
        }
        ++index;
        if (ime_ == text_.size() && chars_ == text_.size()) reset();
        return true;
    }
};
} // namespace nuski::window::detail
