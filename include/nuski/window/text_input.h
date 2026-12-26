// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/window/input.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace nuski::window {

// A result belongs to one editor and one committed document/selection state.
// Preview updates leave this identity intact. Never reuse a token across focus changes.
struct TextInputToken {
    std::uint64_t windowGeneration{};
    std::uint64_t focusEpoch{};
    std::uint64_t editorId{};
    std::uint64_t revision{};
    bool sensitive{};
    bool password{};
    bool readOnly{};
    bool multiline{};
    bool operator==(const TextInputToken&) const = default;
};

// A bounded UTF-8 slice. The anchor and cursor are byte offsets within text.
// The bases locate its first character in the committed document.
struct SurroundingText {
    std::string text;
    std::size_t baseByte{};
    std::size_t baseUtf16{};
    std::size_t anchor{};
    std::size_t cursor{};
};

enum class TextInputQuery : std::uint8_t { Identity, Surrounding, Utf16 };

struct TextInputContext {
    TextInputToken token;
    std::optional<SurroundingText> surrounding{};
};

// Half-open UTF-8 bytes in the committed document, independent of preview text.
struct TextInputRange {
    std::size_t start{};
    std::size_t end{};
};

// Apply as one operation. A replacement applies to the commit, or to the
// preview when there is no commit. An empty commit deletes an explicit range
// only. A missing preview retires the previous preview.
struct TextInputEdit {
    TextInputToken target;
    std::optional<TextInputRange> replacement{};
    std::optional<std::string> commit{};
    std::optional<ImePreeditEvent> preedit{};
    bool hideCursor{};
    // Delete only the portions of replacement outside the document selection.
    // Keep the selected contents, their styles and the direction of selection.
    bool preserveSelection{};

    bool changesDocument() const noexcept {
        return commit && (!commit->empty() || replacement.has_value());
    }
};

// The backend may query this client on the event-loop thread. Missing context
// means the editor has gone away. A stale or invalid edit returns false.
struct TextInputClient {
    std::function<std::optional<TextInputContext>(TextInputQuery)> query;
    std::function<bool(const TextInputEdit&)> apply;
};

} // namespace nuski::window
