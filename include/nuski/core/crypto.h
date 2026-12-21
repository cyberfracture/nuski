// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nuski::core {

using Sha256Digest = std::array<std::uint8_t, 32>;

class Sha256 {
public:
    Sha256();

    void update(std::span<const std::uint8_t> bytes) noexcept;
    void update(std::string_view bytes) noexcept;
    Sha256Digest finalBytes() noexcept;
    std::string finalHex();

private:
    std::array<std::uint32_t, 8> state_{};
    std::array<std::uint8_t, 64> buffer_{};
    std::uint64_t totalBytes_ = 0;
    std::size_t bufferSize_ = 0;
    bool finalized_ = false;
    Sha256Digest digest_{};
};

Sha256Digest sha256(std::span<const std::uint8_t> bytes) noexcept;
std::string sha256Hex(std::span<const std::uint8_t> bytes);
std::string sha256Hex(std::string_view bytes);

// Backward-compatible hexadecimal digest API originally provided alongside core filesystem utilities.
std::string sha256(std::string_view bytes);

std::string base64Encode(std::span<const std::uint8_t> bytes);
std::optional<std::vector<std::uint8_t>> base64Decode(std::string_view text);

std::string uuidV4();

} // namespace nuski::core
