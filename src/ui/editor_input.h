// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/ui/ui_context.h>
#include <nuski/ui/text_input.h>

namespace nuski::ui::detail {
// Let existing editor subclasses filter or transform native input through
// onText/onPreedit. Only the receiving editor can consume the range metadata.
struct EditorInput {
    static bool dispatch(Widget&, const window::TextInputEdit&, UiContext&);
    static bool current(const Widget&, const window::TextInputToken&, const TextInputDocument&, const UiContext&);
    static std::optional<window::TextInputEdit> take(const Widget&, const window::TextInputEvent&, UiContext&);
    static std::optional<window::TextInputEdit> take(const Widget&, const window::ImePreeditEvent&, UiContext&);
};
} // namespace nuski::ui::detail
