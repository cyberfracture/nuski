// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/crypto.h>
#include <optional>

namespace nuski::html {

struct CanonicalQuote {
    std::string text;
    std::uint64_t length{}; // UTF-8 bytes
    std::array<std::uint8_t, 32> sha256{};
    std::string sha256Hex;
};

class CanonicalText {
  public:
    void update(std::string_view chunk);
    CanonicalQuote finish();

  private:
    core::Sha256 hash_;
    std::string text_, name_, entity_;
    char quote_{};
    bool tag_{}, attributes_{}, afterPre_{}, cr_{};
    void emit(std::string_view bytes);
    void consume(char c);
    void inTag(char c);
    void endTag();
    void flushEntity();
};

CanonicalQuote canonicalQuote(std::string_view html);
// No proof for an empty selection or text absent from the canonical projection.
std::optional<CanonicalQuote> canonicalQuoteForSelection(std::string_view html,
                                                         std::string_view selectedPlainText);

} // namespace nuski::html
