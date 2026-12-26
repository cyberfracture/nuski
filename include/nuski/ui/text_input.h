// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/window/text_input.h>

#include <string_view>

namespace nuski::ui {
class UiContext;

// Borrowed only during a query on the UI thread. The UI restricts the slice
// before any surrounding text crosses into a native window.
struct TextInputDocument {
    std::string_view text;
    std::size_t anchor{};
    std::size_t cursor{};
    std::uint64_t revision{};
    bool readOnly{};
    bool multiline{};
};

// Optional for custom editors. Existing onText/onPreedit handlers still work.
class TextInputTarget {
public:
    virtual ~TextInputTarget() = default;
    virtual TextInputDocument textInputDocument() const = 0;
    virtual bool applyTextInput(const window::TextInputEdit& edit, UiContext& ctx) = 0;
    // Optional for editors advertising SemanticAction::SetTextSelection.
    // Both offsets refer to the committed document in UTF-8 bytes.
    virtual bool setTextInputSelection(std::size_t, std::size_t) { return false; }
};
} // namespace nuski::ui
