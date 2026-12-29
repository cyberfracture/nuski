// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace nuski::editing {
struct Selection {
  std::size_t anchor{}, cursor{};
  std::size_t start() const noexcept;
  std::size_t end() const noexcept;
  bool empty() const noexcept { return cursor == anchor; }
  bool operator==(const Selection &) const = default;
};

struct Change {
  Selection range;
  std::string text;
};

// One source splice for multiple edits. Returned carets refer to the new text.
// Offsets are UTF-8 bytes. Overlapping ranges are consumed left to right.
struct Splice {
  std::size_t start{}, end{};
  std::string text;
  std::vector<Selection> carets;
};
Splice plan(std::string_view source, std::vector<Change> changes);

enum class LineAction {
  Sort,
  Descending,
  Unique,
  Reverse,
  TrimEnd,
  RemoveEmpty,
  Join,
  Indent,
  Outdent,
  ToggleComment
};
// Operates on complete LF-delimited lines and preserves a terminal newline.
std::string transformLines(std::string_view text, LineAction action,
                           std::string_view prefix = "    ");

// Incremental offsets for a UTF-8 view. CRLF is one line break.
class Lines {
public:
  void reset(std::string_view source);
  void replace(std::size_t first, std::size_t last, std::string_view inserted);
  std::size_t lineAt(std::size_t position) const noexcept;
  std::size_t start(std::size_t line) const noexcept;
  std::size_t count() const noexcept { return offsets_.size(); }

private:
  std::vector<std::size_t> offsets_{0};
  std::size_t size_{};
};
} // namespace nuski::editing
