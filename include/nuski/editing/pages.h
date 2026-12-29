// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
namespace nuski::editing {
// A logical document composed of immutable source spans and replacement text.
// Offsets are bytes. Neither seeks nor splicing need to read untouched spans.
class PieceBuffer {
public:
  struct Span {
    std::uint64_t offset{}, length{};
    std::string text;
    bool original() const { return text.empty(); }
    Span slice(std::uint64_t skip, std::uint64_t n) const {
      if (original())
        return {offset + skip, n, {}};
      return {0, n,
              text.substr(static_cast<std::size_t>(skip),
                          static_cast<std::size_t>(n))};
    }
  };
  explicit PieceBuffer(std::uint64_t length) : size_(length) {
    if (length)
      pieces_.push_back({0, length, {}});
  }
  std::uint64_t size() const { return size_; }
  const std::vector<Span> &spans() const { return pieces_; }
  void replace(std::uint64_t start, std::uint64_t end, std::string text) {
    if (end < start || end > size_)
      throw std::out_of_range("Invalid piece range");
    auto next = size_ - (end - start);
    if (text.size() > UINT64_MAX - next)
      throw std::length_error("Document too large");
    std::vector<Span> result;
    append(result, 0, start);
    next += text.size();
    if (!text.empty())
      result.push_back({0, text.size(), std::move(text)});
    append(result, end, size_);
    pieces_ = std::move(result);
    size_ = next;
  }
  std::vector<Span> range(std::uint64_t start, std::uint64_t end) const {
    if (end < start || end > size_)
      throw std::out_of_range("Invalid piece range");
    std::vector<Span> result;
    append(result, start, end);
    return result;
  }

private:
  void append(std::vector<Span> &result, std::uint64_t a,
              std::uint64_t b) const {
    std::uint64_t pos{};
    for (const auto &s : pieces_) {
      if (pos >= b)
        break;
      auto start = std::max(pos, a);
      auto cutoff = std::min(pos + s.length, b);
      if (start < cutoff)
        result.push_back(s.slice(start - pos, cutoff - start));
      pos += s.length;
    }
  }
  std::vector<Span> pieces_;
  std::uint64_t size_{};
};

// Window over a larger UTF-8 file. Callers supply a bounded read(offset,
// count). Adjacent windows meet at newlines or complete scalar boundaries for
// long lines.
struct TextPage {
  std::uint64_t start{}, end{};
  std::string text;
  static constexpr std::uint64_t block = 1024 * 1024;
  static std::size_t boundary(std::string_view bytes) {
    auto line = bytes.find('\n');
    if (line != bytes.npos && line < 4096)
      return line + 1;
    std::size_t p{};
    while (p < bytes.size() &&
           (static_cast<unsigned char>(bytes[p]) & 192) == 128)
      ++p;
    if (p < bytes.size() && bytes[p] == '\n')
      ++p;
    return p;
  }
  template <class Read>
  static TextPage load(std::uint64_t length, std::uint64_t position,
                       Read read) {
    if (!length)
      return {};
    position = std::min(length - 1, position);
    auto base = position / block * block;
    auto edge = [&](std::uint64_t offset) {
      if (!offset || offset >= length)
        return std::min(offset, length);
      return offset + boundary(read(offset, std::min<std::uint64_t>(
                                                4096, length - offset)));
    };
    auto endAt = [&](std::uint64_t p) {
      return length - p <= block ? length : edge(p + block);
    };
    auto a = edge(base);
    auto b = endAt(base);
    if (position < a) {
      b = a;
      a = edge(base - block);
    }
    auto data = read(a, b - a);
    if (data.size() != b - a)
      throw std::runtime_error("Short page read");
    return {a, b, std::move(data)};
  }
};
} // namespace nuski::editing
