// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/crypto.h>

#include <algorithm>
#include <bit>
#include <cstring>

namespace nuski::core {
namespace {

using Word = std::uint32_t;
using DigestState = std::array<Word, 8>;

constexpr DigestState initialState{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

constexpr std::array<Word, 64> roundConstants{
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

constexpr std::string_view hexDigits = "0123456789abcdef";
constexpr std::string_view base64Alphabet =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

Word loadBigEndian(const std::uint8_t* bytes) noexcept {
    Word result = 0;
    for (std::size_t i = 0; i < 4; ++i) result = (result << 8) | bytes[i];
    return result;
}

std::array<Word, 64> messageSchedule(const std::uint8_t* block) noexcept {
    std::array<Word, 64> words{};
    for (std::size_t i = 0; i < 16; ++i) words[i] = loadBigEndian(block + 4 * i);
    for (std::size_t i = 16; i < words.size(); ++i) {
        const Word x = words[i - 15];
        const Word y = words[i - 2];
        const Word s0 = std::rotr(x, 7) ^ std::rotr(x, 18) ^ (x >> 3);
        const Word s1 = std::rotr(y, 17) ^ std::rotr(y, 19) ^ (y >> 10);
        words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }
    return words;
}

void compress(DigestState& state, const std::uint8_t* block) noexcept {
    const auto words = messageSchedule(block);
    auto [a, b, c, d, e, f, g, h] = state;
    for (std::size_t i = 0; i < words.size(); ++i) {
        const Word upper = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
        const Word choose = (e & f) ^ (~e & g);
        const Word temporary1 = h + upper + choose + roundConstants[i] + words[i];
        const Word lower = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
        const Word majority = (a & b) ^ (a & c) ^ (b & c);
        h = g;
        g = f;
        f = e;
        e = d + temporary1;
        d = c;
        c = b;
        b = a;
        a = temporary1 + lower + majority;
    }
    const DigestState round{a, b, c, d, e, f, g, h};
    for (std::size_t i = 0; i < state.size(); ++i) state[i] += round[i];
}

std::span<const std::uint8_t> byteSpan(std::string_view bytes) noexcept {
    return {reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()};
}

std::string hexEncode(std::span<const std::uint8_t> bytes) {
    std::string result;
    result.reserve(bytes.size() * 2);
    for (const auto byte : bytes) {
        result += hexDigits[byte >> 4];
        result += hexDigits[byte & 0x0f];
    }
    return result;
}

int base64Value(char c) noexcept {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    return c == '/' ? 63 : -1;
}

std::size_t base64Padding(std::string_view text) noexcept {
    std::size_t padding = 0;
    if (!text.empty() && text.back() == '=') ++padding;
    if (text.size() >= 2 && text[text.size() - 2] == '=') ++padding;
    return padding;
}

bool validPaddingBits(std::string_view text, std::size_t padding) noexcept {
    if (padding == 2) return (base64Value(text[text.size() - 3]) & 0x0f) == 0;
    if (padding == 1) return (base64Value(text[text.size() - 2]) & 0x03) == 0;
    return true;
}

bool validBase64(std::string_view text) noexcept {
    if (text.size() % 4 != 0) return false;
    const auto padding = base64Padding(text);
    if (padding > 2 || padding > text.size() || !validPaddingBits(text, padding)) return false;
    for (std::size_t i = 0; i + padding < text.size(); ++i) {
        if (base64Value(text[i]) < 0) return false;
    }
    return true;
}

} // namespace

Sha256::Sha256() : state_(initialState) {}

void Sha256::update(std::span<const std::uint8_t> bytes) noexcept {
    if (finalized_) return;
    totalBytes_ += bytes.size();
    while (!bytes.empty()) {
        const auto count = std::min(bytes.size(), buffer_.size() - bufferSize_);
        std::memcpy(buffer_.data() + bufferSize_, bytes.data(), count);
        bufferSize_ += count;
        bytes = bytes.subspan(count);
        if (bufferSize_ == buffer_.size()) {
            compress(state_, buffer_.data());
            bufferSize_ = 0;
        }
    }
}

void Sha256::update(std::string_view bytes) noexcept {
    update(byteSpan(bytes));
}

Sha256Digest Sha256::finalBytes() noexcept {
    if (finalized_) return digest_;
    const auto bitLength = totalBytes_ * 8;
    const std::uint8_t terminator = 0x80;
    update({&terminator, 1});
    std::array<std::uint8_t, 64> zeros{};
    const std::size_t zeroCount = bufferSize_ <= 56 ? 56 - bufferSize_ : 120 - bufferSize_;
    update(std::span<const std::uint8_t>(zeros.data(), zeroCount));
    std::array<std::uint8_t, 8> length{};
    for (std::size_t i = 0; i < length.size(); ++i) {
        length[length.size() - 1 - i] = static_cast<std::uint8_t>(bitLength >> (8 * i));
    }
    update(length);
    for (std::size_t i = 0; i < state_.size(); ++i) {
        for (std::size_t byte = 0; byte < 4; ++byte) {
            digest_[4 * i + byte] = static_cast<std::uint8_t>(state_[i] >> (24 - 8 * byte));
        }
    }
    finalized_ = true;
    return digest_;
}

std::string Sha256::finalHex() {
    const auto digest = finalBytes();
    return hexEncode(digest);
}

Sha256Digest sha256(std::span<const std::uint8_t> bytes) noexcept {
    Sha256 hash;
    hash.update(bytes);
    return hash.finalBytes();
}

std::string sha256Hex(std::span<const std::uint8_t> bytes) {
    Sha256 hash;
    hash.update(bytes);
    return hash.finalHex();
}

std::string sha256Hex(std::string_view bytes) {
    return sha256Hex(byteSpan(bytes));
}

std::string sha256(std::string_view bytes) {
    return sha256Hex(bytes);
}

std::string base64Encode(std::span<const std::uint8_t> bytes) {
    std::string result;
    result.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const auto remaining = bytes.size() - i;
        const std::uint32_t b0 = bytes[i];
        const std::uint32_t b1 = remaining > 1 ? bytes[i + 1] : 0;
        const std::uint32_t b2 = remaining > 2 ? bytes[i + 2] : 0;
        const auto triple = (b0 << 16) | (b1 << 8) | b2;
        result += base64Alphabet[(triple >> 18) & 63];
        result += base64Alphabet[(triple >> 12) & 63];
        result += remaining > 1 ? base64Alphabet[(triple >> 6) & 63] : '=';
        result += remaining > 2 ? base64Alphabet[triple & 63] : '=';
    }
    return result;
}

std::optional<std::vector<std::uint8_t>> base64Decode(std::string_view text) {
    if (!validBase64(text)) return std::nullopt;
    const auto padding = base64Padding(text);
    std::vector<std::uint8_t> result;
    result.reserve(text.size() / 4 * 3 - padding);
    for (std::size_t i = 0; i < text.size(); i += 4) {
        const auto v0 = static_cast<std::uint32_t>(base64Value(text[i]));
        const auto v1 = static_cast<std::uint32_t>(base64Value(text[i + 1]));
        const auto v2 = text[i + 2] == '=' ? 0u : static_cast<std::uint32_t>(base64Value(text[i + 2]));
        const auto v3 = text[i + 3] == '=' ? 0u : static_cast<std::uint32_t>(base64Value(text[i + 3]));
        const auto triple = (v0 << 18) | (v1 << 12) | (v2 << 6) | v3;
        result.push_back(static_cast<std::uint8_t>(triple >> 16));
        if (padding < 2 || i + 4 < text.size()) result.push_back(static_cast<std::uint8_t>(triple >> 8));
        if (padding < 1 || i + 4 < text.size()) result.push_back(static_cast<std::uint8_t>(triple));
    }
    return result;
}

} // namespace nuski::core
