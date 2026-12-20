// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/net/net.h>

#include <array>
#include <bit>
#include <random>
#include <stdexcept>

namespace nuski::net::detail {
namespace {

using View = std::string_view;
using Word = std::uint32_t;

void require(bool ok) {
    if (!ok) throw std::runtime_error("Invalid WebSocket frame");
}

void bigEndian(std::string& out, std::uint64_t n, int bytes) {
    while (bytes) out.push_back(static_cast<char>(n >> (8 * --bytes)));
}

std::string randomWords(unsigned count) {
    thread_local std::random_device source;
    thread_local std::mt19937 engine(source());
    // Keep fresh entropy in each mask and nonce. The PRNG alone is predictable.
    std::uniform_int_distribution<Word> word;
    std::string bytes;
    while (count--) bigEndian(bytes, engine() ^ word(source), 4);
    return bytes;
}

std::uint64_t readNumber(View bytes) {
    std::uint64_t n = 0;
    for (unsigned char c : bytes) n = (n << 8) | c;
    return n;
}

std::string base64(View bytes) {
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    Word bits = 0;
    int count = 0;
    for (unsigned char c : bytes) {
        bits = (bits << 8) | c;
        count += 8;
        while (count >= 6) {
            count -= 6;
            out += alphabet[(bits >> count) & 63];
        }
    }
    if (count) out += alphabet[(bits << (6 - count)) & 63];
    while (out.size() % 4) out += '=';
    return out;
}

// SHA-1 is used only to compute the RFC 6455 opening handshake.
using Digest = std::array<Word, 5>;
Word roundFunction(int i, Word b, Word c, Word d) {
    if (i < 20) return (b & c) | (~b & d);
    if (i >= 40 && i < 60) return (b & c) | (b & d) | (c & d);
    return b ^ c ^ d;
}

void compress(Digest& state, View block) {
    constexpr Word k[] = {0x5a827999, 0x6ed9eba1, 0x8f1bbcdc, 0xca62c1d6};
    Word w[80]{};
    for (int i = 0; i < 16; ++i) w[i] = static_cast<Word>(readNumber(block.substr(4 * i, 4)));
    for (int i = 16; i < 80; ++i)
        w[i] = std::rotl(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);
    auto [a, b, c, d, e] = state;
    for (int i = 0; i < 80; ++i) {
        Word next = std::rotl(a, 5) + roundFunction(i, b, c, d) + e + k[i/20] + w[i];
        e = d;
        d = c;
        c = std::rotl(b, 30);
        b = a;
        a = next;
    }
    Digest result{a, b, c, d, e};
    for (unsigned i = 0; i < 5; ++i) state[i] += result[i];
}

std::string handshakeHash(View key) {
    std::string padded(key);
    padded += "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    auto bits = padded.size() * 8;
    padded += static_cast<char>(0x80);
    while (padded.size() % 64 != 56) padded += '\0';
    bigEndian(padded, bits, 8);
    Digest state{0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    for (std::size_t i = 0; i < padded.size(); i += 64)
        compress(state, View(padded).substr(i, 64));
    std::string hash;
    for (Word word : state) bigEndian(hash, word, 4);
    return base64(hash);
}

bool scalar(View& text) {
    unsigned char first = text.front();
    text.remove_prefix(1);
    if (first < 128) return true;
    if (first < 0xc2 || first > 0xf4) return false;
    unsigned count = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
    if (text.size() < count) return false;
    Word value = first & (63u >> count);
    for (unsigned char c : text.substr(0, count)) {
        if ((c & 0xc0) != 0x80) return false;
        value = (value << 6) | (c & 63);
    }
    text.remove_prefix(count);
    constexpr Word minimum[] = {0, 128, 2048, 65536};
    return value >= minimum[count] && value <= 0x10ffff;
}

bool surrogate(View text) {
    return text.size() >= 2 && static_cast<unsigned char>(text[0]) == 0xed &&
           static_cast<unsigned char>(text[1]) >= 0xa0;
}

} // namespace

std::string acceptKey(View key) { return handshakeHash(key); }

std::string nonce() { return base64(randomWords(4)); }

static bool upgradeHeaders(const Response& r) {
    if (r.status != 101 || !hasToken(r.headers, "upgrade", "websocket")) return false;
    if (!hasToken(r.headers, "connection", "upgrade") || hasToken(r.headers, "connection", "close"))
        return false;
    return true;
}

bool validUpgrade(const Response& r, View key) {
    if (!upgradeHeaders(r)) return false;
    bool accepted = false;
    for (const auto& [name, value] : r.headers) {
        if (name == "sec-websocket-extensions" || name == "sec-websocket-protocol") return false;
        if (name != "sec-websocket-accept") continue;
        if (accepted || value != acceptKey(key)) return false;
        accepted = true;
    }
    return accepted;
}

bool validText(View text) {
    while (!text.empty())
        if (surrogate(text) || !scalar(text)) return false;
    return true;
}

static bool validCode(std::uint64_t code) {
    bool protocol = code >= 1000 && code <= 1014 && code != 1004 && code != 1005 && code != 1006;
    return protocol || (code >= 3000 && code <= 4999);
}

bool validClose(View payload) {
    if (payload.empty()) return true;
    if (payload.size() < 2 || payload.size() > 125) return false;
    auto code = readNumber(payload.substr(0, 2));
    return validCode(code) && validText(payload.substr(2));
}

std::string maskedFrame(unsigned opcode, View payload) {
    std::string out(1, static_cast<char>(0x80 | opcode));
    if (payload.size() <= 125) out += static_cast<char>(128 + payload.size());
    else if (payload.size() <= 65535) {
        out += static_cast<char>(254);
        bigEndian(out, payload.size(), 2);
    } else {
        out += static_cast<char>(255);
        bigEndian(out, payload.size(), 8);
    }
    auto mask = randomWords(1);
    out += mask;
    out.reserve(out.size() + payload.size());
    for (std::size_t i = 0; i < payload.size(); ++i) out += payload[i] ^ mask[i % 4];
    return out;
}

void WsDecoder::validate(std::uint64_t length) const {
    if (opcode_ >= 8) {
        require(opcode_ <= 10 && final_ && length <= 125);
        return;
    }
    require(opcode_ <= 2 && (opcode_ == 0) == (fragmented_ != 0));
    require(length <= limit_ - message_.size());
}

bool WsDecoder::header() {
    if (pending_.size() < 2) return false;
    unsigned char first = pending_[0], second = pending_[1];
    require(!(first & 0x70) && !(second & 0x80));
    opcode_ = first & 15;
    final_ = (first & 128) != 0;
    offset_ = second < 126 ? 2 : second == 126 ? 4 : 10;
    if (pending_.size() < offset_) return false;
    std::uint64_t length = second;
    if (offset_ > 2) {
        length = readNumber(View(pending_).substr(2, offset_ - 2));
        require(length >= (offset_ == 4 ? 126u : 65536u) && !(length >> 63));
    }
    validate(length);
    length_ = static_cast<std::size_t>(length);
    return pending_.size() - offset_ >= length_;
}

std::optional<Message> WsDecoder::consume() {
    std::string data = pending_.substr(offset_, length_);
    pending_.erase(0, offset_ + length_);
    if (opcode_ == 8) {
        require(validClose(data));
        return Message{Event::Close, std::move(data)};
    }
    if (opcode_ >= 9) return Message{opcode_ == 9 ? Event::Ping : Event::Pong, std::move(data)};
    if (opcode_) fragmented_ = opcode_;
    message_ += data;
    if (!final_) return {};
    auto type = std::exchange(fragmented_, 0u);
    if (type == 1) require(validText(message_));
    return Message{type == 1 ? Event::Text : Event::Binary, std::exchange(message_, {})};
}

std::optional<Message> WsDecoder::next() {
    while (header()) {
        if (auto message = consume()) return message;
    }
    return {};
}

} // namespace nuski::net::detail
