// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/pdf/pdf_writer.h>

#include <nuski/core/fs.h>

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nuski::pdf {
namespace {

using Byte = std::uint8_t;
using ByteSpan = std::span<const Byte>;
using ByteVec = std::vector<Byte>;

constexpr float kCubicQuarterCircle = 0.55228475f;
constexpr std::size_t kMaxInflateBytes = 128u * 1024u * 1024u;
constexpr std::size_t kLzHashSize = 4096;
constexpr std::size_t kLzWindow = 32768;
constexpr std::size_t kLzMaxMatch = 258;
constexpr std::uint32_t kNoPos = 0xFFFFFFFFu;

constexpr std::array<std::uint16_t, 29> kLenBase = {
    3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
    31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
constexpr std::array<std::uint8_t, 29> kLenExtra = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
    2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
constexpr std::array<std::uint16_t, 30> kDistBase = {
    1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
    33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
    1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
constexpr std::array<std::uint8_t, 30> kDistExtra = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4,  4,  5,  5,  6,
    6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

// ============================================================================
// RFC 1950 Zlib / RFC 1951 Deflate + Inflate (Zero-Dependency)
// ============================================================================

std::uint32_t adler32(ByteSpan data) noexcept {
    std::uint32_t s1 = 1;
    std::uint32_t s2 = 0;
    for (Byte b : data) {
        s1 = (s1 + b) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    return (s2 << 16) | s1;
}

void appendBe32(ByteVec& out, std::uint32_t value) {
    out.push_back(static_cast<Byte>((value >> 24) & 0xFFu));
    out.push_back(static_cast<Byte>((value >> 16) & 0xFFu));
    out.push_back(static_cast<Byte>((value >> 8) & 0xFFu));
    out.push_back(static_cast<Byte>(value & 0xFFu));
}

std::uint32_t readBe32(ByteSpan bytes) noexcept {
    return (std::uint32_t(bytes[0]) << 24) | (std::uint32_t(bytes[1]) << 16) |
           (std::uint32_t(bytes[2]) << 8) | std::uint32_t(bytes[3]);
}

std::uint16_t readBe16(ByteSpan bytes) noexcept {
    return static_cast<std::uint16_t>((std::uint16_t(bytes[0]) << 8) | bytes[1]);
}

ByteVec deflateStoredZlib(ByteSpan data) {
    ByteVec out;
    out.reserve(data.size() + (data.size() / 65535u + 1u) * 5u + 6u);
    out.push_back(0x78);
    out.push_back(0x01);
    if (data.empty()) {
        out.insert(out.end(), {0x01, 0x00, 0x00, 0xFF, 0xFF});
    } else {
        std::size_t offset = 0;
        while (offset < data.size()) {
            const std::size_t chunk = std::min<std::size_t>(65535u, data.size() - offset);
            const Byte isFinal = (offset + chunk == data.size()) ? 1 : 0;
            const auto len = static_cast<std::uint16_t>(chunk);
            const auto nlen = static_cast<std::uint16_t>(len ^ 0xFFFFu);
            out.push_back(isFinal);
            out.push_back(static_cast<Byte>(len & 0xFFu));
            out.push_back(static_cast<Byte>(len >> 8));
            out.push_back(static_cast<Byte>(nlen & 0xFFu));
            out.push_back(static_cast<Byte>(nlen >> 8));
            out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(offset),
                       data.begin() + static_cast<std::ptrdiff_t>(offset + chunk));
            offset += chunk;
        }
    }
    appendBe32(out, adler32(data));
    return out;
}

struct BitWriter {
    ByteVec& out;
    std::uint32_t buf{};
    unsigned count{};

    void writeBits(std::uint32_t val, unsigned bits) {
        buf |= (val << count);
        count += bits;
        while (count >= 8) {
            out.push_back(static_cast<Byte>(buf & 0xFFu));
            buf >>= 8;
            count -= 8;
        }
    }

    void writeReversed(std::uint32_t code, unsigned bits) {
        std::uint32_t rev = 0;
        for (unsigned i = 0; i < bits; ++i) {
            rev = (rev << 1) | ((code >> i) & 1u);
        }
        writeBits(rev, bits);
    }

    void flush() {
        if (count > 0) {
            out.push_back(static_cast<Byte>(buf & 0xFFu));
            buf = 0;
            count = 0;
        }
    }
};

void emitFixedLitLen(BitWriter& bw, unsigned sym) {
    if (sym <= 143u) {
        bw.writeReversed(0x30u + sym, 8);
    } else if (sym <= 255u) {
        bw.writeReversed(0x190u + (sym - 144u), 9);
    } else if (sym <= 279u) {
        bw.writeReversed(sym - 256u, 7);
    } else {
        bw.writeReversed(0xC0u + (sym - 280u), 8);
    }
}

void emitFixedLength(BitWriter& bw, std::size_t length) {
    if (length == 258u) {
        emitFixedLitLen(bw, 285u);
        return;
    }
    std::size_t idx = 0;
    while (idx + 1 < kLenBase.size() && kLenBase[idx + 1] <= length) {
        ++idx;
    }
    emitFixedLitLen(bw, static_cast<unsigned>(257u + idx));
    if (kLenExtra[idx] > 0) {
        bw.writeBits(static_cast<std::uint32_t>(length - kLenBase[idx]), kLenExtra[idx]);
    }
}

void emitFixedDistance(BitWriter& bw, std::size_t distance) {
    std::size_t idx = 0;
    while (idx + 1 < kDistBase.size() && kDistBase[idx + 1] <= distance) {
        ++idx;
    }
    bw.writeReversed(static_cast<std::uint32_t>(idx), 5);
    if (kDistExtra[idx] > 0) {
        bw.writeBits(static_cast<std::uint32_t>(distance - kDistBase[idx]), kDistExtra[idx]);
    }
}

std::size_t lzHash3(const Byte* p) noexcept {
    const std::uint32_t v =
        (std::uint32_t(p[0]) << 16) | (std::uint32_t(p[1]) << 8) | std::uint32_t(p[2]);
    return ((v * 2654435761u) >> 20) & (kLzHashSize - 1u);
}

struct LzMatch {
    std::size_t length{};
    std::size_t distance{};
};

LzMatch findLzMatch(ByteSpan data, std::size_t pos,
                    std::array<std::uint32_t, kLzHashSize>& head) noexcept {
    if (pos + 3u > data.size() || pos >= kNoPos) return {};
    const std::size_t h = lzHash3(data.data() + pos);
    const std::uint32_t prev = head[h];
    head[h] = static_cast<std::uint32_t>(pos);
    if (prev == kNoPos || pos - prev > kLzWindow) return {};
    const std::size_t limit = std::min<std::size_t>(kLzMaxMatch, data.size() - pos);
    std::size_t len = 0;
    while (len < limit && data[prev + len] == data[pos + len]) {
        ++len;
    }
    return len >= 3u ? LzMatch{len, pos - prev} : LzMatch{};
}

void updateHashSpan(ByteSpan data, std::size_t start, std::size_t len,
                    std::array<std::uint32_t, kLzHashSize>& head) noexcept {
    const std::size_t count = std::min<std::size_t>(len, 16u);
    for (std::size_t i = 1; i < count; ++i) {
        if (start + i + 3u <= data.size() && start + i < kNoPos) {
            head[lzHash3(data.data() + start + i)] = static_cast<std::uint32_t>(start + i);
        }
    }
}

ByteVec deflateFixedZlib(ByteSpan data) {
    ByteVec out;
    out.reserve(data.size() / 2u + 16u);
    out.push_back(0x78);
    out.push_back(0x9C);
    BitWriter bw{out};
    bw.writeBits(1u, 1); // BFINAL = 1
    bw.writeBits(1u, 2); // BTYPE = 01 (Fixed Huffman)

    std::array<std::uint32_t, kLzHashSize> head{};
    head.fill(kNoPos);
    std::size_t pos = 0;
    while (pos < data.size()) {
        const LzMatch match = findLzMatch(data, pos, head);
        if (match.length >= 3u) {
            emitFixedLength(bw, match.length);
            emitFixedDistance(bw, match.distance);
            updateHashSpan(data, pos, match.length, head);
            pos += match.length;
        } else {
            emitFixedLitLen(bw, data[pos]);
            ++pos;
        }
    }
    emitFixedLitLen(bw, 256u); // End of block
    bw.flush();
    appendBe32(out, adler32(data));
    return out;
}

class BitReader {
public:
    explicit BitReader(ByteSpan bytes) noexcept : bytes_(bytes) {}

    unsigned read(unsigned count) noexcept {
        while (available_ < count) {
            if (offset_ == bytes_.size()) {
                failed_ = true;
                return 0;
            }
            buffer_ |= static_cast<std::uint64_t>(bytes_[offset_++]) << available_;
            available_ += 8u;
        }
        const unsigned mask = (count == 0u) ? 0u : ((1u << count) - 1u);
        const unsigned val = static_cast<unsigned>(buffer_) & mask;
        buffer_ >>= count;
        available_ -= count;
        return val;
    }

    void align() noexcept { read(available_ % 8u); }
    bool failed() const noexcept { return failed_; }
    bool exhausted() const noexcept { return !failed_ && offset_ == bytes_.size() && available_ < 8u; }

private:
    ByteSpan bytes_;
    std::size_t offset_{};
    std::uint64_t buffer_{};
    unsigned available_{};
    bool failed_{};
};

struct HuffmanTree {
    std::array<unsigned, 16> counts{};
    std::array<unsigned, 288> symbols{};
    unsigned maxLen{};

    bool setOffsets(std::array<unsigned, 16>& offsets, bool allowSingle) const noexcept {
        int open = 1;
        for (unsigned bits = 1; bits <= maxLen; ++bits) {
            open = 2 * open - static_cast<int>(counts[bits]);
            if (open < 0) return false;
            offsets[bits] = offsets[bits - 1] + counts[bits - 1];
        }
        return open == 0 || (allowSingle && maxLen == 1u);
    }

    bool build(ByteSpan lengths, bool allowSingle = false, bool allowEmpty = false) noexcept {
        counts.fill(0);
        maxLen = 0;
        for (Byte len : lengths) {
            if (len > 15u) return false;
            if (len == 0u) continue;
            ++counts[len];
            maxLen = std::max(maxLen, unsigned(len));
        }
        if (maxLen == 0u) return allowEmpty;
        std::array<unsigned, 16> offsets{};
        if (!setOffsets(offsets, allowSingle)) return false;
        for (unsigned sym = 0; sym < lengths.size(); ++sym) {
            if (lengths[sym] != 0u) symbols[offsets[lengths[sym]]++] = sym;
        }
        return true;
    }

    int decode(BitReader& input) const noexcept {
        unsigned code = 0;
        unsigned first = 0;
        unsigned index = 0;
        for (unsigned bits = 1; bits <= maxLen; ++bits) {
            code = (code << 1) | input.read(1);
            if (input.failed()) return -1;
            const unsigned count = counts[bits];
            if (code >= first && code - first < count) {
                return static_cast<int>(symbols[index + (code - first)]);
            }
            index += count;
            first = (first + count) << 1;
        }
        return -1;
    }
};

struct DeflateCodes {
    HuffmanTree literals;
    HuffmanTree distances;
};

DeflateCodes makeFixedCodes() noexcept {
    std::array<Byte, 288> litLens{};
    std::fill_n(litLens.begin(), 144, Byte{8});
    std::fill_n(litLens.begin() + 144, 112, Byte{9});
    std::fill_n(litLens.begin() + 256, 24, Byte{7});
    std::fill_n(litLens.begin() + 280, 8, Byte{8});
    std::array<Byte, 32> distLens{};
    distLens.fill(Byte{5});
    DeflateCodes codes;
    codes.literals.build(litLens);
    codes.distances.build(distLens);
    return codes;
}

bool decodeRunLengths(BitReader& input, const HuffmanTree& codeLens, std::span<Byte> out) noexcept {
    constexpr unsigned kExtra[3] = {2, 3, 7};
    constexpr unsigned kBase[3] = {3, 3, 11};
    std::size_t i = 0;
    while (i < out.size()) {
        const int sym = codeLens.decode(input);
        if (sym < 0) return false;
        if (sym < 16) {
            out[i++] = static_cast<Byte>(sym);
            continue;
        }
        if (sym == 16 && i == 0) return false;
        const unsigned count = kBase[sym - 16] + input.read(kExtra[sym - 16]);
        if (count > out.size() - i) return false;
        const Byte val = (sym == 16) ? out[i - 1] : Byte{0};
        std::fill_n(out.begin() + static_cast<std::ptrdiff_t>(i), count, val);
        i += count;
    }
    return !input.failed();
}

bool readDynamicCodes(BitReader& input, DeflateCodes& codes) noexcept {
    const unsigned nLit = 257u + input.read(5);
    const unsigned nDist = 1u + input.read(5);
    const unsigned nCode = 4u + input.read(4);
    if (nLit > 286u || input.failed()) return false;
    constexpr std::array<unsigned, 19> kOrder = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    std::array<Byte, 19> clLens{};
    for (unsigned i = 0; i < nCode; ++i) {
        clLens[kOrder[i]] = static_cast<Byte>(input.read(3));
    }
    HuffmanTree clTree;
    if (!clTree.build(clLens)) return false;
    std::array<Byte, 318> allLens{};
    if (!decodeRunLengths(input, clTree, std::span(allLens).first(nLit + nDist))) return false;
    return allLens[256] != 0u &&
           codes.literals.build(ByteSpan(allLens).first(nLit), true) &&
           codes.distances.build(ByteSpan(allLens).subspan(nLit, nDist), true, true);
}

unsigned decodeDistance(BitReader& input, const HuffmanTree& distTree) noexcept {
    const int sym = distTree.decode(input);
    if (sym < 0 || sym >= 30) return 0u;
    const unsigned base = kDistBase[static_cast<std::size_t>(sym)];
    const unsigned extra = kDistExtra[static_cast<std::size_t>(sym)];
    return base + (extra > 0u ? input.read(extra) : 0u);
}

bool inflateStoredBlock(BitReader& input, ByteVec& out) {
    input.align();
    const unsigned len = input.read(16);
    const unsigned nlen = input.read(16);
    if ((len ^ nlen) != 0xFFFFu || len > kMaxInflateBytes - out.size()) return false;
    for (unsigned i = 0; i < len; ++i) {
        out.push_back(static_cast<Byte>(input.read(8)));
    }
    return !input.failed();
}

bool validMatchBounds(unsigned dist, unsigned length, unsigned window,
                      std::size_t currentSize) noexcept {
    return dist != 0u && dist <= currentSize && dist <= window &&
           length <= kMaxInflateBytes - currentSize;
}

bool inflateCopyMatch(BitReader& input, int sym, const HuffmanTree& distTree,
                      unsigned window, ByteVec& out) {
    if (sym >= 286) return false;
    const std::size_t idx = static_cast<std::size_t>(sym - 257);
    const unsigned extra = kLenExtra[idx];
    const unsigned length = kLenBase[idx] + (extra > 0u ? input.read(extra) : 0u);
    const unsigned dist = decodeDistance(input, distTree);
    if (!validMatchBounds(dist, length, window, out.size()) || input.failed()) return false;
    for (unsigned i = 0; i < length; ++i) {
        out.push_back(out[out.size() - dist]);
    }
    return true;
}

bool inflateHuffmanBlock(BitReader& input, const DeflateCodes& codes, unsigned window, ByteVec& out) {
    for (;;) {
        const int sym = codes.literals.decode(input);
        if (sym < 0) return false;
        if (sym == 256) return true;
        if (sym < 256) {
            if (out.size() >= kMaxInflateBytes) return false;
            out.push_back(static_cast<Byte>(sym));
        } else if (!inflateCopyMatch(input, sym, codes.distances, window, out)) {
            return false;
        }
    }
}

bool inflateBlock(BitReader& input, unsigned type, unsigned window, ByteVec& out) {
    if (type == 0u) return inflateStoredBlock(input, out);
    if (type == 1u) {
        static const DeflateCodes kFixed = makeFixedCodes();
        return inflateHuffmanBlock(input, kFixed, window, out);
    }
    if (type != 2u) return false;
    DeflateCodes dynamic;
    return readDynamicCodes(input, dynamic) && inflateHuffmanBlock(input, dynamic, window, out);
}

bool validZlibHeader(ByteSpan input) noexcept {
    return input.size() >= 6u && (input[0] & 0x0Fu) == 8u && (input[0] >> 4) <= 7u &&
           readBe16(input) % 31u == 0u && (input[1] & 0x20u) == 0u;
}

// ============================================================================
// Formatting, UTF-8, and PDF Escaping Utilities
// ============================================================================

void appendU64(std::string& out, std::uint64_t val) {
    char buf[32];
    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), val);
    if (ec == std::errc{}) {
        out.append(buf, static_cast<std::size_t>(ptr - buf));
    }
}

void appendFraction(std::string& out, std::uint64_t frac, int decimals) {
    char buf[8];
    for (int i = decimals - 1; i >= 0; --i) {
        buf[i] = static_cast<char>('0' + (frac % 10u));
        frac /= 10u;
    }
    int len = decimals;
    while (len > 0 && buf[len - 1] == '0') {
        --len;
    }
    if (len > 0) {
        out.push_back('.');
        out.append(buf, static_cast<std::size_t>(len));
    }
}

void appendNum(std::string& out, double value, int decimals = 4) {
    if (!std::isfinite(value)) {
        out.push_back('0');
        return;
    }
    static constexpr std::array<std::int64_t, 7> kPow10 = {
        1, 10, 100, 1000, 10000, 100000, 1000000
    };
    const int d = std::clamp(decimals, 0, 6);
    const double clamped = std::clamp(value, -1.0e9, 1.0e9);
    const std::int64_t scale = kPow10[static_cast<std::size_t>(d)];
    const std::int64_t scaled = std::llround(clamped * static_cast<double>(scale));
    if (scaled == 0) {
        out.push_back('0');
        return;
    }
    if (scaled < 0) out.push_back('-');
    const auto mag = static_cast<std::uint64_t>(scaled < 0 ? -scaled : scaled);
    appendU64(out, mag / static_cast<std::uint64_t>(scale));
    const std::uint64_t frac = mag % static_cast<std::uint64_t>(scale);
    if (frac != 0u) appendFraction(out, frac, d);
}

void appendHexByte(std::string& out, Byte b) {
    constexpr char kHex[] = "0123456789ABCDEF";
    out.push_back(kHex[(b >> 4) & 0x0Fu]);
    out.push_back(kHex[b & 0x0Fu]);
}

void appendHex16(std::string& out, std::uint16_t v) {
    appendHexByte(out, static_cast<Byte>((v >> 8) & 0xFFu));
    appendHexByte(out, static_cast<Byte>(v & 0xFFu));
}

void appendUnicodeHex(std::string& out, char32_t cp) {
    if (cp <= 0xFFFFu) {
        appendHex16(out, static_cast<std::uint16_t>(cp));
        return;
    }
    const std::uint32_t u = static_cast<std::uint32_t>(cp) - 0x10000u;
    appendHex16(out, static_cast<std::uint16_t>(0xD800u + (u >> 10)));
    appendHex16(out, static_cast<std::uint16_t>(0xDC00u + (u & 0x3FFu)));
}

void appendOctalEscape(std::string& out, Byte b) {
    out.push_back('\\');
    out.push_back(static_cast<char>('0' + ((b >> 6) & 7u)));
    out.push_back(static_cast<char>('0' + ((b >> 3) & 7u)));
    out.push_back(static_cast<char>('0' + (b & 7u)));
}

bool isPdfSpecialEscape(Byte b) noexcept {
    return b == '\\' || b == '(' || b == ')';
}

char controlEscapeChar(Byte b) noexcept {
    if (b == '\n') return 'n';
    if (b == '\r') return 'r';
    if (b == '\t') return 't';
    return '\0';
}

void appendPdfLiteralByte(std::string& out, Byte b) {
    if (isPdfSpecialEscape(b)) {
        out.push_back('\\');
        out.push_back(static_cast<char>(b));
        return;
    }
    if (const char esc = controlEscapeChar(b); esc != '\0') {
        out.push_back('\\');
        out.push_back(esc);
        return;
    }
    if (b < 0x20u || b >= 0x7Fu) {
        appendOctalEscape(out, b);
    } else {
        out.push_back(static_cast<char>(b));
    }
}

void appendPdfLiteralString(std::string& out, std::string_view text) {
    out.push_back('(');
    for (char ch : text) {
        appendPdfLiteralByte(out, static_cast<Byte>(ch));
    }
    out.push_back(')');
}

bool hasContinuations(std::string_view s, std::size_t pos, std::size_t count) noexcept {
    if (pos + count >= s.size()) return false;
    for (std::size_t i = 1; i <= count; ++i) {
        if ((static_cast<Byte>(s[pos + i]) & 0xC0u) != 0x80u) return false;
    }
    return true;
}

char32_t decodeUtf8Multi(std::string_view s, std::size_t& pos, std::size_t extra,
                         Byte headMask, char32_t minCp) noexcept {
    if (!hasContinuations(s, pos, extra)) {
        ++pos;
        return char32_t{0xFFFDu};
    }
    char32_t cp = static_cast<Byte>(s[pos]) & headMask;
    for (std::size_t i = 1; i <= extra; ++i) {
        cp = (cp << 6) | char32_t(static_cast<Byte>(s[pos + i]) & 0x3Fu);
    }
    pos += extra + 1u;
    return (cp >= minCp && cp <= 0x10FFFFu) ? cp : char32_t{0xFFFDu};
}

char32_t decodeUtf8Seq(std::string_view s, std::size_t& pos) noexcept {
    const auto b0 = static_cast<Byte>(s[pos]);
    if (b0 < 0x80u) {
        ++pos;
        return b0;
    }
    if ((b0 & 0xE0u) == 0xC0u) return decodeUtf8Multi(s, pos, 1u, 0x1Fu, 0x80u);
    if ((b0 & 0xF0u) == 0xE0u) return decodeUtf8Multi(s, pos, 2u, 0x0Fu, 0x800u);
    if ((b0 & 0xF8u) == 0xF0u) return decodeUtf8Multi(s, pos, 3u, 0x07u, 0x10000u);
    ++pos;
    return char32_t{0xFFFDu};
}

std::vector<char32_t> decodeUtf8All(std::string_view utf8) {
    std::vector<char32_t> cps;
    cps.reserve(utf8.size());
    std::size_t pos = 0;
    while (pos < utf8.size()) {
        cps.push_back(decodeUtf8Seq(utf8, pos));
    }
    return cps;
}

std::string utf8ToWinAnsi(std::string_view utf8) {
    std::string out;
    for (char32_t cp : decodeUtf8All(utf8)) {
        if ((cp >= 0x20u && cp <= 0x7Eu) || (cp >= 0xA0u && cp <= 0xFFu)) {
            out.push_back(static_cast<char>(cp));
        } else {
            out.push_back('?');
        }
    }
    return out;
}

bool isPdfNameChar(unsigned char c) noexcept {
    const bool alpha = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    const bool digitOrPunct = (c >= '0' && c <= '9') || c == '_' || c == '-';
    return alpha || digitOrPunct;
}

std::string sanitizePdfName(std::string_view name, std::string_view fallback) {
    std::string out;
    for (char ch : name) {
        if (isPdfNameChar(static_cast<unsigned char>(ch))) out.push_back(ch);
    }
    return out.empty() ? std::string(fallback) : out;
}

// ============================================================================
// Minimal Zero-Dependency TrueType Font Parser (for FontFile2 + CIDFontType2)
// ============================================================================

struct TtfView {
    ByteSpan data;

    bool has(std::size_t off, std::size_t len) const noexcept {
        return off <= data.size() && len <= data.size() - off;
    }

    std::uint16_t u16(std::size_t off) const noexcept {
        return static_cast<std::uint16_t>((std::uint16_t(data[off]) << 8) | data[off + 1]);
    }

    std::int16_t s16(std::size_t off) const noexcept {
        return std::bit_cast<std::int16_t>(u16(off));
    }

    std::uint32_t u32(std::size_t off) const noexcept {
        return (std::uint32_t(data[off]) << 24) | (std::uint32_t(data[off + 1]) << 16) |
               (std::uint32_t(data[off + 2]) << 8) | std::uint32_t(data[off + 3]);
    }

    std::int32_t s32(std::size_t off) const noexcept {
        return std::bit_cast<std::int32_t>(u32(off));
    }
};

constexpr std::uint32_t sfntTag(const char (&s)[5]) noexcept {
    return (std::uint32_t(Byte(s[0])) << 24) | (std::uint32_t(Byte(s[1])) << 16) |
           (std::uint32_t(Byte(s[2])) << 8) | std::uint32_t(Byte(s[3]));
}

ByteSpan findSfntTable(TtfView view, std::uint32_t wanted) noexcept {
    if (!view.has(0, 12)) return {};
    const std::uint32_t sfnt = view.u32(0);
    if (sfnt != 0x00010000u && sfnt != sfntTag("true")) return {};
    const std::size_t numTables = view.u16(4);
    if (!view.has(12, numTables * 16u)) return {};
    for (std::size_t i = 0; i < numTables; ++i) {
        const std::size_t at = 12u + i * 16u;
        if (view.u32(at) != wanted) continue;
        const std::size_t off = view.u32(at + 8);
        const std::size_t len = view.u32(at + 12);
        return view.has(off, len) ? view.data.subspan(off, len) : ByteSpan{};
    }
    return {};
}

struct ParsedTrueType {
    std::string logicalName;
    std::string baseFontName;
    ByteVec rawBytes;
    std::uint16_t unitsPerEm{1000};
    std::int16_t xMin{}, yMin{}, xMax{}, yMax{};
    std::int16_t ascent{800}, descent{-200}, capHeight{700};
    double italicAngle{0.0};
    std::uint16_t numGlyphs{};
    std::vector<std::uint16_t> advances;
    std::size_t cmap4Off{}, cmap4Len{};
    std::size_t cmap12Off{}, cmap12Len{};

    int scaleToPdf(int fontUnits) const noexcept {
        return static_cast<int>(
            std::lround(static_cast<double>(fontUnits) * 1000.0 / static_cast<double>(unitsPerEm)));
    }

    int pdfWidth(std::uint16_t gid) const noexcept {
        if (advances.empty()) return 500;
        const std::size_t idx = gid < advances.size() ? gid : 0u;
        return scaleToPdf(advances[idx]);
    }

    std::uint16_t lookupCmap12(char32_t cp) const noexcept {
        if (cmap12Len < 16u) return 0u;
        const TtfView tbl{ByteSpan(rawBytes).subspan(cmap12Off, cmap12Len)};
        const std::size_t count = tbl.u32(12);
        if (!tbl.has(16, count * 12u)) return 0u;
        std::size_t lo = 0;
        std::size_t hi = count;
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo) / 2u;
            if (tbl.u32(16u + mid * 12u + 4u) < cp) lo = mid + 1u;
            else hi = mid;
        }
        if (lo == count) return 0u;
        const std::size_t at = 16u + lo * 12u;
        const std::uint32_t start = tbl.u32(at);
        const std::uint32_t startGid = tbl.u32(at + 8u);
        if (cp < start) return 0u;
        const std::uint32_t gid = startGid + (static_cast<std::uint32_t>(cp) - start);
        return gid < numGlyphs ? static_cast<std::uint16_t>(gid) : std::uint16_t{0};
    }

    std::uint16_t lookupCmap4Range(TtfView tbl, std::size_t i, std::size_t segCount,
                                   std::uint16_t cp) const noexcept {
        const std::size_t startOff = 16u + segCount * 2u;
        const std::size_t deltaOff = 16u + segCount * 4u;
        const std::size_t rangeOff = 16u + segCount * 6u;
        const std::uint16_t start = tbl.u16(startOff + i * 2u);
        if (cp < start) return 0u;
        const std::uint16_t delta = tbl.u16(deltaOff + i * 2u);
        const std::uint16_t range = tbl.u16(rangeOff + i * 2u);
        std::uint16_t gid = 0u;
        if (range == 0u) {
            gid = static_cast<std::uint16_t>(cp + delta);
        } else {
            const std::size_t glyphAt = rangeOff + i * 2u + range + std::size_t(cp - start) * 2u;
            if (!tbl.has(glyphAt, 2u)) return 0u;
            const std::uint16_t raw = tbl.u16(glyphAt);
            gid = raw == 0u ? std::uint16_t{0} : static_cast<std::uint16_t>(raw + delta);
        }
        return gid < numGlyphs ? gid : std::uint16_t{0};
    }

    std::uint16_t lookupCmap4(char32_t cp) const noexcept {
        if (cmap4Len < 16u || cp > 0xFFFFu) return 0u;
        const TtfView tbl{ByteSpan(rawBytes).subspan(cmap4Off, cmap4Len)};
        const std::size_t segCount = tbl.u16(6) / 2u;
        if (!tbl.has(14, segCount * 8u + 2u)) return 0u;
        std::size_t lo = 0;
        std::size_t hi = segCount;
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo) / 2u;
            if (tbl.u16(14u + mid * 2u) < cp) lo = mid + 1u;
            else hi = mid;
        }
        if (lo == segCount) return 0u;
        return lookupCmap4Range(tbl, lo, segCount, static_cast<std::uint16_t>(cp));
    }

    std::uint16_t lookupGlyph(char32_t cp) const noexcept {
        if (cmap12Len > 0u) return lookupCmap12(cp);
        return lookupCmap4(cp);
    }
};

std::string decodePsNameRecord(TtfView tbl, std::size_t strOff, std::size_t strLen,
                               std::uint16_t platform) {
    if (!tbl.has(strOff, strLen)) return {};
    std::string raw;
    if (platform == 3u) {
        for (std::size_t i = 0; i + 1u < strLen; i += 2u) {
            const std::uint16_t ch = tbl.u16(strOff + i);
            if (ch < 128u) raw.push_back(static_cast<char>(ch));
        }
    } else if (platform == 1u) {
        for (std::size_t i = 0; i < strLen; ++i) {
            raw.push_back(static_cast<char>(tbl.data[strOff + i]));
        }
    }
    return sanitizePdfName(raw, "");
}

std::string parsePostScriptName(ByteSpan nameTable, std::string_view fallback) {
    const TtfView tbl{nameTable};
    if (!tbl.has(0, 6)) return sanitizePdfName(fallback, "NuskiTTF");
    const std::size_t count = tbl.u16(2);
    const std::size_t storage = tbl.u16(4);
    if (!tbl.has(6, count * 12u)) return sanitizePdfName(fallback, "NuskiTTF");
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t rec = 6u + i * 12u;
        if (tbl.u16(rec + 6u) != 6u) continue; // nameID 6 = PostScript name
        const std::uint16_t plat = tbl.u16(rec);
        const std::string decoded =
            decodePsNameRecord(tbl, storage + tbl.u16(rec + 10u), tbl.u16(rec + 8u), plat);
        if (!decoded.empty()) return decoded;
    }
    return sanitizePdfName(fallback, "NuskiTTF");
}

bool isUnicodeCmapSubtable(std::uint16_t plat, std::uint16_t enc) noexcept {
    return plat == 0u || (plat == 3u && (enc == 1u || enc == 10u));
}

void recordCmapSubtable(ParsedTrueType& font, TtfView tbl,
                        std::size_t cmapBase, std::size_t subOff) noexcept {
    if (!tbl.has(subOff, 12u)) return;
    const std::uint16_t fmt = tbl.u16(subOff);
    if (fmt == 4u) {
        const std::size_t len = tbl.u16(subOff + 2u);
        if (tbl.has(subOff, len)) {
            font.cmap4Off = cmapBase + subOff;
            font.cmap4Len = len;
        }
    } else if (fmt == 12u) {
        const std::size_t len = tbl.u32(subOff + 4u);
        if (tbl.has(subOff, len)) {
            font.cmap12Off = cmapBase + subOff;
            font.cmap12Len = len;
        }
    }
}

bool parseTtfCmap(ParsedTrueType& font, ByteSpan cmap) noexcept {
    const TtfView tbl{cmap};
    if (!tbl.has(0, 4)) return false;
    const std::size_t count = tbl.u16(2);
    if (!tbl.has(4, count * 8u)) return false;
    const std::size_t cmapBase = static_cast<std::size_t>(cmap.data() - font.rawBytes.data());
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t rec = 4u + i * 8u;
        if (isUnicodeCmapSubtable(tbl.u16(rec), tbl.u16(rec + 2u))) {
            recordCmapSubtable(font, tbl, cmapBase, tbl.u32(rec + 4u));
        }
    }
    return font.cmap4Len > 0u || font.cmap12Len > 0u;
}

bool loadTtfAdvances(ParsedTrueType& font, ByteSpan hmtx, std::uint16_t numHMetrics) {
    if (numHMetrics == 0u || hmtx.size() < std::size_t(numHMetrics) * 4u) return false;
    const TtfView hm{hmtx};
    font.advances.resize(font.numGlyphs);
    for (std::size_t g = 0; g < font.numGlyphs; ++g) {
        const std::size_t idx = std::min<std::size_t>(g, std::size_t(numHMetrics) - 1u);
        font.advances[g] = hm.u16(idx * 4u);
    }
    return true;
}

bool parseTtfMetrics(ParsedTrueType& font, TtfView view) {
    const ByteSpan head = findSfntTable(view, sfntTag("head"));
    const ByteSpan hhea = findSfntTable(view, sfntTag("hhea"));
    const ByteSpan maxp = findSfntTable(view, sfntTag("maxp"));
    if (head.size() < 54u || hhea.size() < 36u || maxp.size() < 6u) return false;
    const TtfView hv{head};
    const TtfView hh{hhea};
    font.unitsPerEm = hv.u16(18);
    font.numGlyphs = TtfView{maxp}.u16(4);
    if (font.unitsPerEm == 0u || font.numGlyphs == 0u) return false;
    font.xMin = hv.s16(36);
    font.yMin = hv.s16(38);
    font.xMax = hv.s16(40);
    font.yMax = hv.s16(42);
    font.ascent = hh.s16(4);
    font.descent = hh.s16(6);
    font.capHeight = static_cast<std::int16_t>(font.ascent * 7 / 10);
    return loadTtfAdvances(font, findSfntTable(view, sfntTag("hmtx")), hh.u16(34));
}

void parseOptionalTtfTables(ParsedTrueType& font, TtfView view, std::string_view logicalName) {
    font.baseFontName = parsePostScriptName(findSfntTable(view, sfntTag("name")), logicalName);
    const ByteSpan os2 = findSfntTable(view, sfntTag("OS/2"));
    if (os2.size() >= 90u && TtfView{os2}.u16(0) >= 2u) {
        const std::int16_t ch = TtfView{os2}.s16(88);
        if (ch > 0) font.capHeight = ch;
    }
    const ByteSpan post = findSfntTable(view, sfntTag("post"));
    if (post.size() >= 8u) {
        font.italicAngle = static_cast<double>(TtfView{post}.s32(4)) / 65536.0;
    }
}

std::optional<ParsedTrueType> parseTrueTypeFont(std::string_view logicalName, ByteSpan ttfBytes) {
    ParsedTrueType font;
    font.logicalName = std::string(logicalName);
    font.rawBytes.assign(ttfBytes.begin(), ttfBytes.end());
    const TtfView view{font.rawBytes};
    if (!parseTtfMetrics(font, view)) return std::nullopt;
    const ByteSpan cmap = findSfntTable(view, sfntTag("cmap"));
    if (cmap.empty() || !parseTtfCmap(font, cmap)) return std::nullopt;
    parseOptionalTtfTables(font, view, logicalName);
    return font;
}

// ============================================================================
// Vector Geometry Helpers (Rounded Rects, Quadratic Elevation, DrawList)
// ============================================================================

gfx::VectorPathData buildRoundedRectPath(gfx::RectF box, gfx::CornerRadii radii) {
    gfx::VectorPathData path;
    const gfx::CornerRadii r = radii.fitted(box);
    const float x = box.x;
    const float y = box.y;
    const float w = box.width;
    const float h = box.height;
    const float k = kCubicQuarterCircle;

    path.moveTo(x + r.tl, y);
    path.lineTo(x + w - r.tr, y);
    if (r.tr > 0.0f) {
        path.cubicTo(x + w - r.tr + k * r.tr, y, x + w, y + r.tr - k * r.tr, x + w, y + r.tr);
    }
    path.lineTo(x + w, y + h - r.br);
    if (r.br > 0.0f) {
        path.cubicTo(x + w, y + h - r.br + k * r.br, x + w - r.br + k * r.br, y + h,
                     x + w - r.br, y + h);
    }
    path.lineTo(x + r.bl, y + h);
    if (r.bl > 0.0f) {
        path.cubicTo(x + r.bl - k * r.bl, y + h, x, y + h - r.bl + k * r.bl, x, y + h - r.bl);
    }
    path.lineTo(x, y + r.tl);
    if (r.tl > 0.0f) {
        path.cubicTo(x, y + r.tl - k * r.tl, x + r.tl - k * r.tl, y, x + r.tl, y);
    }
    path.close();
    return path;
}

bool hasAnyRadius(gfx::CornerRadii r) noexcept {
    return r.tl > 0.0f || r.tr > 0.0f || r.br > 0.0f || r.bl > 0.0f;
}

gfx::PointF mapPoint(const gfx::Transform2D& tf, gfx::PointF p) noexcept {
    return tf.isIdentity() ? p : tf.map(p);
}

void emitPoint(std::string& s, gfx::PointF p) {
    appendNum(s, p.x);
    s.push_back(' ');
    appendNum(s, p.y);
}

void emitQuadAsCubic(std::string& s, gfx::PointF p0, gfx::PointF ctrl, gfx::PointF p1) {
    const gfx::PointF c1{p0.x + (2.0f / 3.0f) * (ctrl.x - p0.x),
                         p0.y + (2.0f / 3.0f) * (ctrl.y - p0.y)};
    const gfx::PointF c2{p1.x + (2.0f / 3.0f) * (ctrl.x - p1.x),
                         p1.y + (2.0f / 3.0f) * (ctrl.y - p1.y)};
    emitPoint(s, c1);
    s.push_back(' ');
    emitPoint(s, c2);
    s.push_back(' ');
    emitPoint(s, p1);
    s.append(" c\n");
}

void emitCubicOp(std::string& s, gfx::PointF c1, gfx::PointF c2, gfx::PointF p) {
    emitPoint(s, c1);
    s.push_back(' ');
    emitPoint(s, c2);
    s.push_back(' ');
    emitPoint(s, p);
    s.append(" c\n");
}

struct PathCursor {
    gfx::PointF current{};
    gfx::PointF start{};
    std::size_t ptIdx{};
};

void emitCurveVerb(std::string& s, const gfx::VectorPathData& path, gfx::PathVerb verb,
                   const gfx::Transform2D& tf, PathCursor& cur) {
    if (verb == gfx::PathVerb::Quad && cur.ptIdx + 1u < path.points.size()) {
        const gfx::PointF ctrl = mapPoint(tf, path.points[cur.ptIdx++]);
        const gfx::PointF to = mapPoint(tf, path.points[cur.ptIdx++]);
        emitQuadAsCubic(s, cur.current, ctrl, to);
        cur.current = to;
    } else if (verb == gfx::PathVerb::Cubic && cur.ptIdx + 2u < path.points.size()) {
        const gfx::PointF c1 = mapPoint(tf, path.points[cur.ptIdx++]);
        const gfx::PointF c2 = mapPoint(tf, path.points[cur.ptIdx++]);
        const gfx::PointF to = mapPoint(tf, path.points[cur.ptIdx++]);
        emitCubicOp(s, c1, c2, to);
        cur.current = to;
    }
}

void emitPathVerb(std::string& s, const gfx::VectorPathData& path, gfx::PathVerb verb,
                  const gfx::Transform2D& tf, PathCursor& cur) {
    if (verb == gfx::PathVerb::Move && cur.ptIdx < path.points.size()) {
        cur.current = mapPoint(tf, path.points[cur.ptIdx++]);
        cur.start = cur.current;
        emitPoint(s, cur.current);
        s.append(" m\n");
    } else if (verb == gfx::PathVerb::Line && cur.ptIdx < path.points.size()) {
        cur.current = mapPoint(tf, path.points[cur.ptIdx++]);
        emitPoint(s, cur.current);
        s.append(" l\n");
    } else if (verb == gfx::PathVerb::Close) {
        s.append("h\n");
        cur.current = cur.start;
    } else {
        emitCurveVerb(s, path, verb, tf, cur);
    }
}

void emitPath(std::string& s, const gfx::VectorPathData& path,
              const gfx::Transform2D& tf = {}) {
    PathCursor cur{};
    for (gfx::PathVerb verb : path.verbs) {
        emitPathVerb(s, path, verb, tf, cur);
    }
}

void emitRectGeometry(std::string& s, gfx::RectF rect, gfx::CornerRadii radii,
                      const gfx::Transform2D& tf = {}) {
    if (!hasAnyRadius(radii) && tf.isIdentity()) {
        appendNum(s, rect.x);
        s.push_back(' ');
        appendNum(s, rect.y);
        s.push_back(' ');
        appendNum(s, rect.width);
        s.push_back(' ');
        appendNum(s, rect.height);
        s.append(" re\n");
        return;
    }
    emitPath(s, buildRoundedRectPath(rect, radii), tf);
}

void emitTransformCm(std::string& s, const gfx::Transform2D& tf) {
    if (tf.isIdentity()) return;
    appendNum(s, tf.a, 6);
    s.push_back(' ');
    appendNum(s, tf.b, 6);
    s.push_back(' ');
    appendNum(s, tf.c, 6);
    s.push_back(' ');
    appendNum(s, tf.d, 6);
    s.push_back(' ');
    appendNum(s, tf.e, 4);
    s.push_back(' ');
    appendNum(s, tf.f, 4);
    s.append(" cm\n");
}

void emitRgb(std::string& s, gfx::Rgba8 c, const char* op) {
    appendNum(s, static_cast<double>(c.r) / 255.0, 4);
    s.push_back(' ');
    appendNum(s, static_cast<double>(c.g) / 255.0, 4);
    s.push_back(' ');
    appendNum(s, static_cast<double>(c.b) / 255.0, 4);
    s.push_back(' ');
    s.append(op);
    s.push_back('\n');
}

void emitStrokeState(std::string& s, const gfx::StrokeStyle& st) {
    appendNum(s, std::max(0.0f, st.width));
    s.append(" w\n");
    appendU64(s, static_cast<std::uint64_t>(st.cap));
    s.append(" J\n");
    appendU64(s, static_cast<std::uint64_t>(st.join));
    s.append(" j\n");
    appendNum(s, std::max(1.0f, st.miterLimit));
    s.append(" M\n");
    s.push_back('[');
    for (std::size_t i = 0; i < st.dashes.size(); ++i) {
        if (i > 0u) s.push_back(' ');
        appendNum(s, std::max(0.0f, st.dashes[i]));
    }
    s.append("] ");
    appendNum(s, st.dashOffset);
    s.append(" d\n");
}

// ============================================================================
// DrawList -> VectorCommand Conversion
// ============================================================================

std::vector<std::uint16_t> collectClipChain(const gfx::DrawList& list, std::uint16_t clipId) {
    std::vector<std::uint16_t> chain;
    const auto clips = list.clips();
    const auto parents = list.clipParents();
    std::uint16_t id = clipId;
    std::size_t guard = 0;
    while (id != 0u && id < clips.size() && id < parents.size() && guard < clips.size()) {
        chain.push_back(id);
        id = parents[id];
        ++guard;
    }
    std::reverse(chain.begin(), chain.end());
    return chain;
}

void appendDrawListRoundedRectBorder(std::vector<gfx::VectorCommand>& out,
                                     gfx::RectF box, gfx::CornerRadii radii,
                                     float borderWidth, gfx::Rgba8 borderColor) {
    if (!(borderWidth > 0.0f) || borderColor.a == 0u) return;
    const float inset = borderWidth * 0.5f;
    if (box.width <= borderWidth || box.height <= borderWidth) {
        gfx::VectorCommand fill{};
        fill.kind = gfx::VectorCmdKind::FillRect;
        fill.rect = box;
        fill.radii = radii;
        fill.paint.kind = gfx::PaintKind::Solid;
        fill.paint.color = borderColor;
        out.push_back(std::move(fill));
        return;
    }
    const gfx::RectF insetBox{box.x + inset, box.y + inset,
                              box.width - borderWidth, box.height - borderWidth};
    const gfx::CornerRadii insetRadii{
        std::max(0.0f, radii.tl - inset), std::max(0.0f, radii.tr - inset),
        std::max(0.0f, radii.br - inset), std::max(0.0f, radii.bl - inset)
    };
    gfx::VectorCommand stroke{};
    stroke.kind = gfx::VectorCmdKind::StrokePath;
    stroke.path = buildRoundedRectPath(insetBox, insetRadii);
    stroke.stroke.width = borderWidth;
    stroke.paint.kind = gfx::PaintKind::Solid;
    stroke.paint.color = borderColor;
    out.push_back(std::move(stroke));
}

void convertRoundedRectPrim(std::vector<gfx::VectorCommand>& out, const gfx::DrawPrim& prim) {
    const gfx::RectF box{prim.x0, prim.y0, prim.x1 - prim.x0, prim.y1 - prim.y0};
    if (box.empty()) return;
    const gfx::CornerRadii radii{prim.p0, prim.p1, prim.p2, prim.p3};
    const gfx::Rgba8 fill = gfx::Rgba8::unpack(prim.fill_rgba).unpremultiply();
    const gfx::Rgba8 aux = gfx::Rgba8::unpack(prim.aux_rgba).unpremultiply();

    if ((prim.flags & gfx::VerticalGradient) != 0u) {
        gfx::VectorCommand cmd{};
        cmd.kind = gfx::VectorCmdKind::FillRect;
        cmd.rect = box;
        cmd.radii = radii;
        cmd.paint.kind = gfx::PaintKind::LinearGradient;
        cmd.paint.x0 = box.x;
        cmd.paint.y0 = box.y;
        cmd.paint.x1 = box.x;
        cmd.paint.y1 = box.bottom();
        cmd.paint.stops = {{0.0f, fill}, {1.0f, aux}};
        out.push_back(std::move(cmd));
        return;
    }
    if (fill.a > 0u) {
        gfx::VectorCommand cmd{};
        cmd.kind = gfx::VectorCmdKind::FillRect;
        cmd.rect = box;
        cmd.radii = radii;
        cmd.paint.kind = gfx::PaintKind::Solid;
        cmd.paint.color = fill;
        out.push_back(std::move(cmd));
    }
    const float borderWidth = static_cast<float>(prim.param_8_8) / 256.0f;
    appendDrawListRoundedRectBorder(out, box, radii, borderWidth, aux);
}

void convertCapsulePrim(std::vector<gfx::VectorCommand>& out, const gfx::DrawPrim& prim) {
    const float radius = static_cast<float>(prim.param_8_8) / 256.0f;
    const gfx::Rgba8 color = gfx::Rgba8::unpack(prim.fill_rgba).unpremultiply();
    if (!(radius > 0.0f) || color.a == 0u) return;
    if (prim.p0 == prim.p2 && prim.p1 == prim.p3) {
        gfx::VectorCommand dot{};
        dot.kind = gfx::VectorCmdKind::FillRect;
        dot.rect = {prim.p0 - radius, prim.p1 - radius, radius * 2.0f, radius * 2.0f};
        dot.radii = gfx::CornerRadii::uniform(radius);
        dot.paint.kind = gfx::PaintKind::Solid;
        dot.paint.color = color;
        out.push_back(std::move(dot));
        return;
    }
    gfx::VectorCommand seg{};
    seg.kind = gfx::VectorCmdKind::StrokePath;
    seg.path.moveTo(prim.p0, prim.p1);
    seg.path.lineTo(prim.p2, prim.p3);
    seg.stroke.width = radius * 2.0f;
    seg.stroke.cap = gfx::LineCap::Round;
    seg.stroke.join = gfx::LineJoin::Round;
    seg.paint.kind = gfx::PaintKind::Solid;
    seg.paint.color = color;
    out.push_back(std::move(seg));
}

void convertShadowPrim(std::vector<gfx::VectorCommand>& out, const gfx::DrawPrim& prim) {
    const gfx::Rgba8 color = gfx::Rgba8::unpack(prim.fill_rgba).unpremultiply();
    if (color.a == 0u || !(prim.aux0 > 0.0f) || !(prim.aux1 > 0.0f)) return;
    const float cx = (prim.x0 + prim.x1) * 0.5f;
    const float cy = (prim.y0 + prim.y1) * 0.5f;
    gfx::VectorCommand cmd{};
    cmd.kind = gfx::VectorCmdKind::FillRect;
    cmd.rect = {cx - prim.aux0, cy - prim.aux1, prim.aux0 * 2.0f, prim.aux1 * 2.0f};
    cmd.radii = {prim.p0, prim.p1, prim.p2, prim.p3};
    cmd.paint.kind = gfx::PaintKind::Solid;
    cmd.paint.color = color;
    cmd.opacity = 0.5f;
    out.push_back(std::move(cmd));
}

void convertDrawPrim(std::vector<gfx::VectorCommand>& out, const gfx::DrawPrim& prim) {
    const auto kind = static_cast<gfx::PrimKind>(prim.kind);
    if (kind == gfx::PrimKind::RoundedRect) {
        convertRoundedRectPrim(out, prim);
    } else if (kind == gfx::PrimKind::Capsule) {
        convertCapsulePrim(out, prim);
    } else if (kind == gfx::PrimKind::Shadow) {
        convertShadowPrim(out, prim);
    }
}

std::vector<gfx::VectorCommand> convertDrawList(const gfx::DrawList& list) {
    std::vector<gfx::VectorCommand> cmds;
    const auto clips = list.clips();
    for (const gfx::DrawPrim& prim : list.prims()) {
        const auto chain = collectClipChain(list, prim.clip_id);
        if (!chain.empty()) {
            gfx::VectorCommand save{};
            save.kind = gfx::VectorCmdKind::Save;
            cmds.push_back(save);
            for (std::uint16_t id : chain) {
                const gfx::ClipRect& cr = clips[id];
                gfx::VectorCommand clip{};
                clip.kind = gfx::VectorCmdKind::ClipRect;
                clip.rect = {cr.x0, cr.y0, cr.x1 - cr.x0, cr.y1 - cr.y0};
                clip.radii = {cr.r_tl, cr.r_tr, cr.r_br, cr.r_bl};
                cmds.push_back(clip);
            }
        }
        convertDrawPrim(cmds, prim);
        if (!chain.empty()) {
            gfx::VectorCommand restore{};
            restore.kind = gfx::VectorCmdKind::Restore;
            cmds.push_back(restore);
        }
    }
    return cmds;
}

// ============================================================================
// PDF 1.4 Document Serialization Engine
// ============================================================================

struct StoredPage {
    float width{612.0f};
    float height{792.0f};
    gfx::Rgba8 background{};
    std::vector<gfx::VectorCommand> commands;
};

struct ShadingSpec {
    gfx::PaintKind kind{gfx::PaintKind::LinearGradient};
    float x0{}, y0{}, x1{}, y1{};
    float r0{}, r1{};
    std::vector<gfx::GradientStop> stops;
};

struct ImageSpec {
    std::uint32_t width{};
    std::uint32_t height{};
    ByteVec rgb;
    ByteVec alpha;
    bool hasAlpha{};
};

struct FontUsage {
    std::set<std::uint16_t> usedGids;
    std::map<std::uint16_t, char32_t> toUnicode;
};

struct BuiltPage {
    float width{};
    float height{};
    std::string content;
    std::set<std::uint32_t> extGStates;
    std::set<std::uint32_t> shadings;
    std::set<std::uint32_t> images;
    bool usesHelvetica{};
    std::set<std::size_t> usedTtfIndices;
};

struct PdfObject {
    std::string dict;
    ByteVec stream;
    bool hasStream{};
};

struct GradientSegment {
    float t0{}, t1{};
    gfx::Rgba8 c0{}, c1{};
};

std::vector<gfx::GradientStop> normalizeStops(const ShadingSpec& spec) {
    std::vector<gfx::GradientStop> stops = spec.stops;
    for (auto& st : stops) {
        st.offset = std::clamp(st.offset, 0.0f, 1.0f);
    }
    std::stable_sort(stops.begin(), stops.end(),
                     [](const auto& a, const auto& b) { return a.offset < b.offset; });
    if (stops.empty()) {
        stops.push_back({0.0f, {0, 0, 0, 255}});
        stops.push_back({1.0f, {0, 0, 0, 255}});
    }
    if (stops.front().offset > 0.0f) stops.insert(stops.begin(), {0.0f, stops.front().color});
    if (stops.back().offset < 1.0f) stops.push_back({1.0f, stops.back().color});
    return stops;
}

std::vector<GradientSegment> buildGradientSegments(const ShadingSpec& spec) {
    const auto stops = normalizeStops(spec);
    std::vector<GradientSegment> segs;
    for (std::size_t i = 0; i + 1u < stops.size(); ++i) {
        if (stops[i + 1u].offset > stops[i].offset) {
            segs.push_back({stops[i].offset, stops[i + 1u].offset,
                            stops[i].color, stops[i + 1u].color});
        }
    }
    if (segs.empty()) {
        segs.push_back({0.0f, 1.0f, stops.front().color, stops.back().color});
    }
    return segs;
}

std::string formatFunctionType2(gfx::Rgba8 c0, gfx::Rgba8 c1) {
    std::string s = "<< /FunctionType 2 /Domain [0 1] /C0 [";
    appendNum(s, c0.r / 255.0);
    s.push_back(' ');
    appendNum(s, c0.g / 255.0);
    s.push_back(' ');
    appendNum(s, c0.b / 255.0);
    s.append("] /C1 [");
    appendNum(s, c1.r / 255.0);
    s.push_back(' ');
    appendNum(s, c1.g / 255.0);
    s.push_back(' ');
    appendNum(s, c1.b / 255.0);
    s.append("] /N 1 >>");
    return s;
}

std::string formatShadingFunctionDict(const ShadingSpec& spec) {
    const auto segs = buildGradientSegments(spec);
    if (segs.size() == 1u) {
        return formatFunctionType2(segs[0].c0, segs[0].c1);
    }
    std::string s = "<< /FunctionType 3 /Domain [0 1] /Functions [";
    for (std::size_t i = 0; i < segs.size(); ++i) {
        if (i > 0u) s.push_back(' ');
        s.append(formatFunctionType2(segs[i].c0, segs[i].c1));
    }
    s.append("] /Bounds [");
    for (std::size_t i = 0; i + 1u < segs.size(); ++i) {
        if (i > 0u) s.push_back(' ');
        appendNum(s, segs[i].t1);
    }
    s.append("] /Encode [");
    for (std::size_t i = 0; i < segs.size(); ++i) {
        if (i > 0u) s.push_back(' ');
        s.append("0 1");
    }
    s.append("] >>");
    return s;
}

std::string formatShadingDict(const ShadingSpec& spec, std::uint32_t funcObjId) {
    std::string s;
    if (spec.kind == gfx::PaintKind::RadialGradient) {
        s = "<< /ShadingType 3 /ColorSpace /DeviceRGB /Coords [";
        appendNum(s, spec.x0);
        s.push_back(' ');
        appendNum(s, spec.y0);
        s.push_back(' ');
        appendNum(s, std::max(0.0f, spec.r0));
        s.push_back(' ');
        appendNum(s, spec.x1);
        s.push_back(' ');
        appendNum(s, spec.y1);
        s.push_back(' ');
        appendNum(s, std::max(0.0f, spec.r1));
    } else {
        const bool degenerate = (spec.x0 == spec.x1 && spec.y0 == spec.y1);
        s = "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [";
        appendNum(s, spec.x0);
        s.push_back(' ');
        appendNum(s, spec.y0);
        s.push_back(' ');
        appendNum(s, degenerate ? spec.x1 + 0.001f : spec.x1);
        s.push_back(' ');
        appendNum(s, spec.y1);
    }
    s.append("] /Function ");
    appendU64(s, funcObjId);
    s.append(" 0 R /Extend [true true] >>");
    return s;
}

std::string buildToUnicodeCMap(const std::map<std::uint16_t, char32_t>& mapping) {
    std::string out =
        "/CIDInit /ProcSet findresource begin\n"
        "12 dict begin\n"
        "begincmap\n"
        "/CIDSystemInfo\n"
        "<< /Registry (Adobe)\n"
        "   /Ordering (UCS)\n"
        "   /Supplement 0\n"
        ">> def\n"
        "/CMapName /Adobe-Identity-UCS def\n"
        "/CMapType 2 def\n"
        "1 begincodespacerange\n"
        "<0000> <FFFF>\n"
        "endcodespacerange\n";
    std::vector<std::pair<std::uint16_t, char32_t>> entries(mapping.begin(), mapping.end());
    std::size_t idx = 0;
    while (idx < entries.size()) {
        const std::size_t chunk = std::min<std::size_t>(100u, entries.size() - idx);
        appendU64(out, chunk);
        out.append(" beginbfchar\n");
        for (std::size_t k = 0; k < chunk; ++k) {
            out.push_back('<');
            appendHex16(out, entries[idx + k].first);
            out.append("> <");
            appendUnicodeHex(out, entries[idx + k].second);
            out.append(">\n");
        }
        out.append("endbfchar\n");
        idx += chunk;
    }
    out.append(
        "endcmap\n"
        "CMapName currentdict /CMap defineresource pop\n"
        "end\n"
        "end\n");
    return out;
}

std::string buildWidthArray(const ParsedTrueType& font, const std::set<std::uint16_t>& usedGids) {
    std::string out = "[";
    auto it = usedGids.begin();
    while (it != usedGids.end()) {
        const std::uint16_t startGid = *it;
        if (out.size() > 1u) out.push_back(' ');
        appendU64(out, startGid);
        out.append(" [");
        std::uint16_t prev = startGid;
        bool first = true;
        while (it != usedGids.end() && (first || *it == prev + 1u)) {
            if (!first) out.push_back(' ');
            appendNum(out, font.pdfWidth(*it), 0);
            prev = *it;
            first = false;
            ++it;
        }
        out.push_back(']');
    }
    out.push_back(']');
    return out;
}

class PdfSerializer {
public:
    PdfSerializer(const PdfOptions& options, const std::vector<ParsedTrueType>& fonts,
                  const std::vector<StoredPage>& pages)
        : options_(options), fonts_(fonts), pages_(pages) {
        fontUsage_.resize(fonts_.size());
    }

    ByteVec serialize() {
        buildAllPages();
        assignObjects();
        return emitPdfBytes();
    }

private:
    std::uint32_t allocObject() {
        objects_.push_back({});
        return static_cast<std::uint32_t>(objects_.size());
    }

    std::uint32_t addStreamObject(std::string extraDict, ByteSpan rawBytes) {
        const std::uint32_t id = allocObject();
        PdfObject& obj = objects_[id - 1u];
        obj.hasStream = true;
        if (options_.compressStreams) {
            obj.stream = zlibCompress(rawBytes, true);
        } else {
            obj.stream.assign(rawBytes.begin(), rawBytes.end());
        }
        obj.dict = "<< ";
        if (!extraDict.empty()) {
            obj.dict.append(extraDict);
            obj.dict.push_back(' ');
        }
        if (options_.compressStreams) {
            obj.dict.append("/Filter /FlateDecode ");
        }
        obj.dict.append("/Length ");
        appendU64(obj.dict, obj.stream.size());
        obj.dict.append(" >>");
        return id;
    }

    std::uint32_t internExtGState(float alpha) {
        const auto key = static_cast<std::uint16_t>(
            std::clamp(std::lround(static_cast<double>(alpha) * 1000.0), 0l, 1000l));
        const auto it = extGStateMap_.find(key);
        if (it != extGStateMap_.end()) return it->second;
        const std::uint32_t idx = static_cast<std::uint32_t>(extGStates_.size());
        extGStates_.push_back(static_cast<double>(key) / 1000.0);
        extGStateMap_[key] = idx;
        return idx;
    }

    void emitAlphaState(BuiltPage& page, float alpha) {
        if (alpha >= 0.9995f) return;
        const std::uint32_t gs = internExtGState(alpha);
        page.extGStates.insert(gs);
        page.content.append("/GS");
        appendU64(page.content, gs + 1u);
        page.content.append(" gs\n");
    }

    std::uint32_t addShading(BuiltPage& page, const gfx::VectorPaint& paint) {
        ShadingSpec spec{};
        spec.kind = paint.kind;
        spec.x0 = paint.x0;
        spec.y0 = paint.y0;
        spec.x1 = paint.x1;
        spec.y1 = paint.y1;
        spec.r0 = paint.r0;
        spec.r1 = paint.r1;
        spec.stops = paint.stops;
        const std::uint32_t idx = static_cast<std::uint32_t>(shadings_.size());
        shadings_.push_back(std::move(spec));
        page.shadings.insert(idx);
        return idx;
    }

    std::optional<std::size_t> findTrueTypeFont(std::string_view name) const noexcept {
        if (name.empty()) return std::nullopt;
        for (std::size_t i = 0; i < fonts_.size(); ++i) {
            if (fonts_[i].logicalName == name) return i;
        }
        return std::nullopt;
    }

    void emitFillWithPaint(BuiltPage& page, const gfx::VectorCommand& cmd, bool isRect) {
        const char* fillOp = (cmd.fillRule == gfx::FillRule::EvenOdd) ? "f*" : "f";
        const char* clipOp = (cmd.fillRule == gfx::FillRule::EvenOdd) ? "W* n" : "W n";
        page.content.append("q\n");
        emitTransformCm(page.content, cmd.transform);
        if (cmd.paint.kind == gfx::PaintKind::Solid) {
            const float alpha = std::clamp(cmd.opacity, 0.0f, 1.0f) * (cmd.paint.color.a / 255.0f);
            emitAlphaState(page, alpha);
            emitRgb(page.content, cmd.paint.color, "rg");
            if (isRect) emitRectGeometry(page.content, cmd.rect, cmd.radii);
            else emitPath(page.content, cmd.path);
            page.content.append(fillOp);
            page.content.push_back('\n');
        } else {
            emitAlphaState(page, std::clamp(cmd.opacity, 0.0f, 1.0f));
            if (isRect) emitRectGeometry(page.content, cmd.rect, cmd.radii);
            else emitPath(page.content, cmd.path);
            page.content.append(clipOp);
            page.content.push_back('\n');
            const std::uint32_t shIdx = addShading(page, cmd.paint);
            page.content.append("/Sh");
            appendU64(page.content, shIdx + 1u);
            page.content.append(" sh\n");
        }
        page.content.append("Q\n");
    }

    void emitStrokePath(BuiltPage& page, const gfx::VectorCommand& cmd) {
        if (cmd.path.empty()) return;
        const gfx::Rgba8 col = (cmd.paint.kind == gfx::PaintKind::Solid || cmd.paint.stops.empty())
                                   ? cmd.paint.color
                                   : cmd.paint.stops.front().color;
        const float alpha = std::clamp(cmd.opacity, 0.0f, 1.0f) * (col.a / 255.0f);
        page.content.append("q\n");
        emitTransformCm(page.content, cmd.transform);
        emitAlphaState(page, alpha);
        emitRgb(page.content, col, "RG");
        emitStrokeState(page.content, cmd.stroke);
        emitPath(page.content, cmd.path);
        page.content.append("S\nQ\n");
    }

    void emitDrawImage(BuiltPage& page, const gfx::VectorCommand& cmd) {
        const std::size_t pixelCount = std::size_t(cmd.imageWidth) * std::size_t(cmd.imageHeight);
        if (pixelCount == 0u || cmd.imageRgba.size() < pixelCount * 4u || cmd.rect.empty()) return;
        ImageSpec img{};
        img.width = cmd.imageWidth;
        img.height = cmd.imageHeight;
        img.rgb.resize(pixelCount * 3u);
        img.alpha.resize(pixelCount);
        for (std::size_t i = 0; i < pixelCount; ++i) {
            img.rgb[i * 3u + 0u] = cmd.imageRgba[i * 4u + 0u];
            img.rgb[i * 3u + 1u] = cmd.imageRgba[i * 4u + 1u];
            img.rgb[i * 3u + 2u] = cmd.imageRgba[i * 4u + 2u];
            const Byte a = cmd.imageRgba[i * 4u + 3u];
            img.alpha[i] = a;
            if (a != 255u) img.hasAlpha = true;
        }
        const std::uint32_t imgIdx = static_cast<std::uint32_t>(images_.size());
        images_.push_back(std::move(img));
        page.images.insert(imgIdx);

        page.content.append("q\n");
        emitTransformCm(page.content, cmd.transform);
        emitAlphaState(page, std::clamp(cmd.opacity, 0.0f, 1.0f));
        const gfx::Transform2D imgTf{cmd.rect.width, 0.0f, 0.0f, -cmd.rect.height,
                                     cmd.rect.x, cmd.rect.y + cmd.rect.height};
        emitTransformCm(page.content, imgTf);
        page.content.append("/Im");
        appendU64(page.content, imgIdx + 1u);
        page.content.append(" Do\nQ\n");
    }

    void emitHelveticaText(BuiltPage& page, const gfx::VectorCommand& cmd) {
        std::string text = cmd.utf8Text;
        float x = cmd.rect.x;
        float y = cmd.rect.y;
        if (!cmd.glyphs.empty()) {
            x = cmd.glyphs.front().x;
            y = cmd.glyphs.front().y;
            if (text.empty()) {
                for (const auto& g : cmd.glyphs) {
                    if (g.unicode >= 0x20u && g.unicode <= 0x7Eu) {
                        text.push_back(static_cast<char>(g.unicode));
                    }
                }
            }
        }
        if (text.empty()) return;
        page.usesHelvetica = true;
        page.content.append("BT\n/F0 ");
        appendNum(page.content, cmd.fontSize);
        page.content.append(" Tf\n1 0 0 -1 ");
        appendNum(page.content, x);
        page.content.push_back(' ');
        appendNum(page.content, y);
        page.content.append(" Tm\n");
        appendPdfLiteralString(page.content, utf8ToWinAnsi(text));
        page.content.append(" Tj\nET\n");
    }

    void appendGlyphToTj(std::string& out, const ParsedTrueType& font, FontUsage& usage,
                         const gfx::VectorTextGlyph& g, float fontSize,
                         float& cursorX, bool& inHex) {
        const std::uint16_t gid = g.glyphId != 0u ? g.glyphId : font.lookupGlyph(g.unicode);
        usage.usedGids.insert(gid);
        if (g.unicode != 0u) usage.toUnicode[gid] = g.unicode;
        const double adj = -static_cast<double>(g.x - cursorX) * 1000.0 / static_cast<double>(fontSize);
        if (std::abs(adj) >= 0.5) {
            if (inHex) { out.push_back('>'); inHex = false; }
            out.push_back(' ');
            appendNum(out, adj, 1);
            out.push_back(' ');
        }
        if (!inHex) { out.push_back('<'); inHex = true; }
        appendHex16(out, gid);
        cursorX = g.x + static_cast<float>(font.pdfWidth(gid)) * fontSize / 1000.0f;
    }

    void emitTtfGlyphRun(BuiltPage& page, std::size_t fontIdx, float fontSize,
                         std::span<const gfx::VectorTextGlyph> glyphs) {
        const ParsedTrueType& font = fonts_[fontIdx];
        FontUsage& usage = fontUsage_[fontIdx];
        std::size_t i = 0;
        while (i < glyphs.size()) {
            const float baselineY = glyphs[i].y;
            float cursorX = glyphs[i].x;
            page.content.append("1 0 0 -1 ");
            appendNum(page.content, cursorX);
            page.content.push_back(' ');
            appendNum(page.content, baselineY);
            page.content.append(" Tm\n[");
            bool inHex = false;
            while (i < glyphs.size() && std::abs(glyphs[i].y - baselineY) <= 1e-3f) {
                appendGlyphToTj(page.content, font, usage, glyphs[i], fontSize, cursorX, inHex);
                ++i;
            }
            if (inHex) page.content.push_back('>');
            page.content.append("] TJ\n");
        }
    }

    void emitTtfUtf8Run(BuiltPage& page, std::size_t fontIdx, const gfx::VectorCommand& cmd) {
        const ParsedTrueType& font = fonts_[fontIdx];
        FontUsage& usage = fontUsage_[fontIdx];
        const auto cps = decodeUtf8All(cmd.utf8Text);
        if (cps.empty()) return;
        page.content.append("1 0 0 -1 ");
        appendNum(page.content, cmd.rect.x);
        page.content.push_back(' ');
        appendNum(page.content, cmd.rect.y);
        page.content.append(" Tm\n<");
        for (char32_t cp : cps) {
            const std::uint16_t gid = font.lookupGlyph(cp);
            usage.usedGids.insert(gid);
            if (cp != 0u) usage.toUnicode[gid] = cp;
            appendHex16(page.content, gid);
        }
        page.content.append("> Tj\n");
    }

    void emitTrueTypeText(BuiltPage& page, std::size_t fontIdx, const gfx::VectorCommand& cmd) {
        page.usedTtfIndices.insert(fontIdx);
        page.content.append("BT\n/F");
        appendU64(page.content, fontIdx + 1u);
        page.content.push_back(' ');
        appendNum(page.content, cmd.fontSize);
        page.content.append(" Tf\n");
        if (!cmd.glyphs.empty()) {
            emitTtfGlyphRun(page, fontIdx, cmd.fontSize, cmd.glyphs);
        } else {
            emitTtfUtf8Run(page, fontIdx, cmd);
        }
        page.content.append("ET\n");
    }

    void emitDrawText(BuiltPage& page, const gfx::VectorCommand& cmd) {
        if (!(cmd.fontSize > 0.0f)) return;
        if (cmd.glyphs.empty() && cmd.utf8Text.empty()) return;
        const float alpha = std::clamp(cmd.opacity, 0.0f, 1.0f) * (cmd.paint.color.a / 255.0f);
        page.content.append("q\n");
        emitTransformCm(page.content, cmd.transform);
        emitAlphaState(page, alpha);
        emitRgb(page.content, cmd.paint.color, "rg");
        const auto fontIdx = findTrueTypeFont(cmd.fontName);
        if (fontIdx) {
            emitTrueTypeText(page, *fontIdx, cmd);
        } else {
            emitHelveticaText(page, cmd);
        }
        page.content.append("Q\n");
    }

    void emitDrawCommand(BuiltPage& page, const gfx::VectorCommand& cmd) {
        switch (cmd.kind) {
        case gfx::VectorCmdKind::FillRect:
            if (!cmd.rect.empty()) emitFillWithPaint(page, cmd, true);
            break;
        case gfx::VectorCmdKind::FillPath:
            if (!cmd.path.empty()) emitFillWithPaint(page, cmd, false);
            break;
        case gfx::VectorCmdKind::StrokePath:
            emitStrokePath(page, cmd);
            break;
        case gfx::VectorCmdKind::DrawImageRgba:
            emitDrawImage(page, cmd);
            break;
        case gfx::VectorCmdKind::DrawTextRun:
            emitDrawText(page, cmd);
            break;
        default:
            break;
        }
    }

    void emitClipOp(BuiltPage& page, gfx::FillRule rule) {
        page.content.append(rule == gfx::FillRule::EvenOdd ? "W* n\n" : "W n\n");
    }

    void emitCommand(BuiltPage& page, const gfx::VectorCommand& cmd) {
        if (cmd.kind == gfx::VectorCmdKind::Save) {
            page.content.append("q\n");
            emitTransformCm(page.content, cmd.transform);
        } else if (cmd.kind == gfx::VectorCmdKind::Restore) {
            page.content.append("Q\n");
        } else if (cmd.kind == gfx::VectorCmdKind::ClipRect && !cmd.rect.empty()) {
            emitRectGeometry(page.content, cmd.rect, cmd.radii, cmd.transform);
            emitClipOp(page, cmd.fillRule);
        } else if (cmd.kind == gfx::VectorCmdKind::ClipPath && !cmd.path.empty()) {
            emitPath(page.content, cmd.path, cmd.transform);
            emitClipOp(page, cmd.fillRule);
        } else {
            emitDrawCommand(page, cmd);
        }
    }

    void buildAllPages() {
        builtPages_.reserve(pages_.size());
        for (const StoredPage& sp : pages_) {
            BuiltPage bp{};
            bp.width = sp.width > 0.0f ? sp.width : 612.0f;
            bp.height = sp.height > 0.0f ? sp.height : 792.0f;
            bp.content.append("q\n1 0 0 -1 0 ");
            appendNum(bp.content, bp.height);
            bp.content.append(" cm\n");
            if (sp.background.a > 0u) {
                gfx::VectorCommand bg{};
                bg.kind = gfx::VectorCmdKind::FillRect;
                bg.rect = {0.0f, 0.0f, bp.width, bp.height};
                bg.paint.kind = gfx::PaintKind::Solid;
                bg.paint.color = sp.background;
                emitFillWithPaint(bp, bg, true);
            }
            for (const auto& cmd : sp.commands) {
                emitCommand(bp, cmd);
            }
            bp.content.append("Q\n");
            builtPages_.push_back(std::move(bp));
        }
    }

    static bool hasAnyMetadata(const PdfMetadata& m) noexcept {
        return !m.title.empty() || !m.author.empty() || !m.subject.empty() ||
               !m.creator.empty() || !m.producer.empty();
    }

    static void appendInfoField(std::string& d, std::string_view key, const std::string& val) {
        if (val.empty()) return;
        d.push_back(' ');
        d.append(key);
        d.push_back(' ');
        appendPdfLiteralString(d, val);
    }

    void assignInfoObject() {
        const auto& m = options_.metadata;
        if (!hasAnyMetadata(m)) return;
        infoObjId_ = allocObject();
        std::string d = "<<";
        appendInfoField(d, "/Title", m.title);
        appendInfoField(d, "/Author", m.author);
        appendInfoField(d, "/Subject", m.subject);
        appendInfoField(d, "/Creator", m.creator);
        appendInfoField(d, "/Producer", m.producer);
        d.append(" >>");
        objects_[infoObjId_ - 1u].dict = std::move(d);
    }

    std::uint32_t emitTrueTypeObjects(std::size_t fontIdx) {
        const ParsedTrueType& font = fonts_[fontIdx];
        const FontUsage& usage = fontUsage_[fontIdx];

        std::string ffExtra = "/Length1 ";
        appendU64(ffExtra, font.rawBytes.size());
        const std::uint32_t fontFile2Id = addStreamObject(std::move(ffExtra), font.rawBytes);

        const std::uint32_t descId = allocObject();
        {
            std::string d = "<< /Type /FontDescriptor /FontName /" + font.baseFontName +
                            " /Flags 32 /FontBBox [";
            appendNum(d, font.scaleToPdf(font.xMin), 0);
            d.push_back(' ');
            appendNum(d, font.scaleToPdf(font.yMin), 0);
            d.push_back(' ');
            appendNum(d, font.scaleToPdf(font.xMax), 0);
            d.push_back(' ');
            appendNum(d, font.scaleToPdf(font.yMax), 0);
            d.append("] /ItalicAngle ");
            appendNum(d, font.italicAngle, 2);
            d.append(" /Ascent ");
            appendNum(d, font.scaleToPdf(font.ascent), 0);
            d.append(" /Descent ");
            appendNum(d, font.scaleToPdf(font.descent), 0);
            d.append(" /CapHeight ");
            appendNum(d, font.scaleToPdf(font.capHeight), 0);
            d.append(" /StemV 80 /FontFile2 ");
            appendU64(d, fontFile2Id);
            d.append(" 0 R >>");
            objects_[descId - 1u].dict = std::move(d);
        }

        const std::uint32_t cidId = allocObject();
        {
            std::string d = "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /" + font.baseFontName +
                            " /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >>"
                            " /FontDescriptor ";
            appendU64(d, descId);
            d.append(" 0 R /CIDToGIDMap /Identity /DW ");
            appendNum(d, font.pdfWidth(0), 0);
            if (!usage.usedGids.empty()) {
                d.append(" /W ");
                d.append(buildWidthArray(font, usage.usedGids));
            }
            d.append(" >>");
            objects_[cidId - 1u].dict = std::move(d);
        }

        const std::string cmapText = buildToUnicodeCMap(usage.toUnicode);
        const ByteSpan cmapBytes(reinterpret_cast<const Byte*>(cmapText.data()), cmapText.size());
        const std::uint32_t toUnicodeId = addStreamObject("", cmapBytes);

        const std::uint32_t type0Id = allocObject();
        {
            std::string d = "<< /Type /Font /Subtype /Type0 /BaseFont /" + font.baseFontName +
                            " /Encoding /Identity-H /DescendantFonts [";
            appendU64(d, cidId);
            d.append(" 0 R] /ToUnicode ");
            appendU64(d, toUnicodeId);
            d.append(" 0 R >>");
            objects_[type0Id - 1u].dict = std::move(d);
        }
        return type0Id;
    }

    void assignFontObjects() {
        bool anyHelvetica = false;
        std::vector<bool> usedTtf(fonts_.size(), false);
        for (const auto& bp : builtPages_) {
            if (bp.usesHelvetica) anyHelvetica = true;
            for (std::size_t idx : bp.usedTtfIndices) usedTtf[idx] = true;
        }
        if (anyHelvetica) {
            helveticaObjId_ = allocObject();
            objects_[helveticaObjId_ - 1u].dict =
                "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>";
        }
        ttfType0ObjIds_.assign(fonts_.size(), 0u);
        for (std::size_t i = 0; i < fonts_.size(); ++i) {
            if (usedTtf[i]) ttfType0ObjIds_[i] = emitTrueTypeObjects(i);
        }
    }

    void assignResourceObjects() {
        extGStateObjIds_.reserve(extGStates_.size());
        for (double alpha : extGStates_) {
            const std::uint32_t id = allocObject();
            std::string d = "<< /Type /ExtGState /ca ";
            appendNum(d, alpha, 3);
            d.append(" /CA ");
            appendNum(d, alpha, 3);
            d.append(" >>");
            objects_[id - 1u].dict = std::move(d);
            extGStateObjIds_.push_back(id);
        }
        shadingObjIds_.reserve(shadings_.size());
        for (const ShadingSpec& sh : shadings_) {
            const std::uint32_t fnId = allocObject();
            objects_[fnId - 1u].dict = formatShadingFunctionDict(sh);
            const std::uint32_t shId = allocObject();
            objects_[shId - 1u].dict = formatShadingDict(sh, fnId);
            shadingObjIds_.push_back(shId);
        }
        imageObjIds_.reserve(images_.size());
        for (const ImageSpec& img : images_) {
            std::uint32_t smaskId = 0u;
            if (img.hasAlpha) {
                std::string smDict = "/Type /XObject /Subtype /Image /Width ";
                appendU64(smDict, img.width);
                smDict.append(" /Height ");
                appendU64(smDict, img.height);
                smDict.append(" /ColorSpace /DeviceGray /BitsPerComponent 8");
                smaskId = addStreamObject(std::move(smDict), img.alpha);
            }
            std::string imDict = "/Type /XObject /Subtype /Image /Width ";
            appendU64(imDict, img.width);
            imDict.append(" /Height ");
            appendU64(imDict, img.height);
            imDict.append(" /ColorSpace /DeviceRGB /BitsPerComponent 8");
            if (smaskId != 0u) {
                imDict.append(" /SMask ");
                appendU64(imDict, smaskId);
                imDict.append(" 0 R");
            }
            imageObjIds_.push_back(addStreamObject(std::move(imDict), img.rgb));
        }
    }

    static void appendResourceSubdict(std::string& out, std::string_view key,
                                      std::string_view prefix,
                                      const std::set<std::uint32_t>& indices,
                                      const std::vector<std::uint32_t>& objIds) {
        if (indices.empty()) return;
        out.push_back(' ');
        out.append(key);
        out.append(" <<");
        for (std::uint32_t idx : indices) {
            out.push_back(' ');
            out.append(prefix);
            appendU64(out, idx + 1u);
            out.push_back(' ');
            appendU64(out, objIds[idx]);
            out.append(" 0 R");
        }
        out.append(" >>");
    }

    void appendFontResources(std::string& out, const BuiltPage& bp) const {
        if (!bp.usesHelvetica && bp.usedTtfIndices.empty()) return;
        out.append(" /Font <<");
        if (bp.usesHelvetica) {
            out.append(" /F0 ");
            appendU64(out, helveticaObjId_);
            out.append(" 0 R");
        }
        for (std::size_t idx : bp.usedTtfIndices) {
            out.append(" /F");
            appendU64(out, idx + 1u);
            out.push_back(' ');
            appendU64(out, ttfType0ObjIds_[idx]);
            out.append(" 0 R");
        }
        out.append(" >>");
    }

    std::string buildPageResources(const BuiltPage& bp) const {
        std::string r = "<<";
        appendFontResources(r, bp);
        appendResourceSubdict(r, "/ExtGState", "/GS", bp.extGStates, extGStateObjIds_);
        appendResourceSubdict(r, "/Shading", "/Sh", bp.shadings, shadingObjIds_);
        appendResourceSubdict(r, "/XObject", "/Im", bp.images, imageObjIds_);
        r.append(" >>");
        return r;
    }

    void assignObjects() {
        catalogObjId_ = allocObject(); // 1
        pagesObjId_ = allocObject();   // 2
        assignInfoObject();
        assignFontObjects();
        assignResourceObjects();

        std::vector<std::uint32_t> pageObjIds;
        pageObjIds.reserve(builtPages_.size());
        for (const BuiltPage& bp : builtPages_) {
            const ByteSpan rawContent(
                reinterpret_cast<const Byte*>(bp.content.data()), bp.content.size());
            const std::uint32_t contentId = addStreamObject("", rawContent);
            const std::uint32_t pageId = allocObject();
            std::string d = "<< /Type /Page /Parent ";
            appendU64(d, pagesObjId_);
            d.append(" 0 R /MediaBox [0 0 ");
            appendNum(d, bp.width);
            d.push_back(' ');
            appendNum(d, bp.height);
            d.append("] /Resources ");
            d.append(buildPageResources(bp));
            d.append(" /Contents ");
            appendU64(d, contentId);
            d.append(" 0 R >>");
            objects_[pageId - 1u].dict = std::move(d);
            pageObjIds.push_back(pageId);
        }

        std::string pagesDict = "<< /Type /Pages /Kids [";
        for (std::size_t i = 0; i < pageObjIds.size(); ++i) {
            if (i > 0u) pagesDict.push_back(' ');
            appendU64(pagesDict, pageObjIds[i]);
            pagesDict.append(" 0 R");
        }
        pagesDict.append("] /Count ");
        appendU64(pagesDict, pageObjIds.size());
        pagesDict.append(" >>");
        objects_[pagesObjId_ - 1u].dict = std::move(pagesDict);

        std::string catalogDict = "<< /Type /Catalog /Pages ";
        appendU64(catalogDict, pagesObjId_);
        catalogDict.append(" 0 R >>");
        objects_[catalogObjId_ - 1u].dict = std::move(catalogDict);
    }

    static void appendStr(ByteVec& out, std::string_view sv) {
        out.insert(out.end(), sv.begin(), sv.end());
    }

    static void appendXrefEntry(ByteVec& out, std::size_t offset) {
        char line[21];
        std::size_t v = offset;
        for (int i = 9; i >= 0; --i) {
            line[i] = static_cast<char>('0' + (v % 10u));
            v /= 10u;
        }
        constexpr std::string_view kSuffix = " 00000 n \n";
        for (std::size_t i = 0; i < kSuffix.size(); ++i) {
            line[10u + i] = kSuffix[i];
        }
        out.insert(out.end(), line, line + 20);
    }

    ByteVec emitPdfBytes() const {
        ByteVec out;
        out.reserve(4096u);
        constexpr Byte kHeader[] = {'%', 'P', 'D', 'F', '-', '1', '.', '4', '\n',
                                    '%', 0xE2, 0xE3, 0xCF, 0xD3, '\n'};
        out.insert(out.end(), std::begin(kHeader), std::end(kHeader));

        std::vector<std::size_t> offsets;
        offsets.reserve(objects_.size());
        for (std::size_t i = 0; i < objects_.size(); ++i) {
            offsets.push_back(out.size());
            std::string hdr;
            appendU64(hdr, i + 1u);
            hdr.append(" 0 obj\n");
            appendStr(out, hdr);
            appendStr(out, objects_[i].dict);
            if (objects_[i].hasStream) {
                appendStr(out, "\nstream\n");
                out.insert(out.end(), objects_[i].stream.begin(), objects_[i].stream.end());
                appendStr(out, "\nendstream\nendobj\n");
            } else {
                appendStr(out, "\nendobj\n");
            }
        }

        const std::size_t xrefOffset = out.size();
        std::string xrefHdr = "xref\n0 ";
        appendU64(xrefHdr, objects_.size() + 1u);
        xrefHdr.push_back('\n');
        appendStr(out, xrefHdr);
        appendStr(out, "0000000000 65535 f \n");
        for (std::size_t off : offsets) {
            appendXrefEntry(out, off);
        }

        std::string trailer = "trailer\n<< /Size ";
        appendU64(trailer, objects_.size() + 1u);
        trailer.append(" /Root ");
        appendU64(trailer, catalogObjId_);
        trailer.append(" 0 R");
        if (infoObjId_ != 0u) {
            trailer.append(" /Info ");
            appendU64(trailer, infoObjId_);
            trailer.append(" 0 R");
        }
        trailer.append(" >>\nstartxref\n");
        appendU64(trailer, xrefOffset);
        trailer.append("\n%%EOF\n");
        appendStr(out, trailer);
        return out;
    }

    const PdfOptions& options_;
    const std::vector<ParsedTrueType>& fonts_;
    const std::vector<StoredPage>& pages_;

    std::vector<BuiltPage> builtPages_;
    std::vector<FontUsage> fontUsage_;
    std::vector<double> extGStates_;
    std::map<std::uint16_t, std::uint32_t> extGStateMap_;
    std::vector<ShadingSpec> shadings_;
    std::vector<ImageSpec> images_;

    std::vector<PdfObject> objects_;
    std::uint32_t catalogObjId_{};
    std::uint32_t pagesObjId_{};
    std::uint32_t infoObjId_{};
    std::uint32_t helveticaObjId_{};
    std::vector<std::uint32_t> ttfType0ObjIds_;
    std::vector<std::uint32_t> extGStateObjIds_;
    std::vector<std::uint32_t> shadingObjIds_;
    std::vector<std::uint32_t> imageObjIds_;
};

} // namespace

// ============================================================================
// Public Zlib API
// ============================================================================

std::vector<std::uint8_t> zlibCompress(std::span<const std::uint8_t> input, bool useFixedHuffman) {
    if (!useFixedHuffman) return deflateStoredZlib(input);
    ByteVec fixed = deflateFixedZlib(input);
    if (fixed.size() <= input.size() + 11u) return fixed;
    return deflateStoredZlib(input);
}

std::optional<std::vector<std::uint8_t>> zlibDecompress(std::span<const std::uint8_t> input) {
    if (!validZlibHeader(input)) return std::nullopt;
    const unsigned window = 256u << (input[0] >> 4);
    BitReader reader(input.subspan(2, input.size() - 6u));
    ByteVec out;
    bool isFinal = false;
    do {
        isFinal = reader.read(1) != 0u;
        const unsigned type = reader.read(2);
        if (reader.failed() || !inflateBlock(reader, type, window, out)) return std::nullopt;
    } while (!isFinal);
    if (!reader.exhausted()) return std::nullopt;
    if (adler32(out) != readBe32(input.last(4))) return std::nullopt;
    return out;
}

// ============================================================================
// Public PdfDocument API
// ============================================================================

struct PdfDocument::Impl {
    PdfOptions options;
    std::vector<ParsedTrueType> fonts;
    std::vector<StoredPage> pages;
};

PdfDocument::PdfDocument(PdfOptions options)
    : impl_(std::make_unique<Impl>(Impl{std::move(options), {}, {}})) {}

PdfDocument::~PdfDocument() = default;
PdfDocument::PdfDocument(PdfDocument&&) noexcept = default;
PdfDocument& PdfDocument::operator=(PdfDocument&&) noexcept = default;

void PdfDocument::setMetadata(PdfMetadata metadata) {
    impl_->options.metadata = std::move(metadata);
}

void PdfDocument::setCompressStreams(bool compress) noexcept {
    impl_->options.compressStreams = compress;
}

bool PdfDocument::registerTrueTypeFont(std::string_view fontName,
                                       std::span<const std::uint8_t> ttfBytes) {
    if (fontName.empty() || ttfBytes.empty()) return false;
    auto parsed = parseTrueTypeFont(fontName, ttfBytes);
    if (!parsed) return false;
    for (auto& existing : impl_->fonts) {
        if (existing.logicalName == fontName) {
            existing = std::move(*parsed);
            return true;
        }
    }
    impl_->fonts.push_back(std::move(*parsed));
    return true;
}

static bool setPdfError(std::string* error, std::string_view message) {
    if (error) *error = std::string(message);
    return false;
}

bool PdfDocument::registerTrueTypeFontFile(std::string_view fontName,
                                           const std::filesystem::path& path,
                                           std::string* error) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return setPdfError(error, "Failed to open TrueType font file");
    const auto endPos = file.tellg();
    if (endPos <= 0) return setPdfError(error, "TrueType font file is empty");
    ByteVec bytes(static_cast<std::size_t>(endPos));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), endPos)) {
        return setPdfError(error, "Failed to read TrueType font file");
    }
    if (!registerTrueTypeFont(fontName, bytes)) {
        return setPdfError(error, "Invalid TrueType font data");
    }
    return true;
}

void PdfDocument::addPage(const gfx::VectorRecording& recording) {
    addPage(recording.width, recording.height, recording.commands, recording.background);
}

void PdfDocument::addPage(float width, float height, std::span<const gfx::VectorCommand> commands,
                          gfx::Rgba8 background) {
    StoredPage page{};
    page.width = width > 0.0f ? width : 612.0f;
    page.height = height > 0.0f ? height : 792.0f;
    page.background = background;
    page.commands.assign(commands.begin(), commands.end());
    impl_->pages.push_back(std::move(page));
}

void PdfDocument::addDrawListPage(float width, float height, const gfx::DrawList& drawList,
                                  gfx::Rgba8 background) {
    const auto cmds = convertDrawList(drawList);
    addPage(width, height, cmds, background);
}

std::size_t PdfDocument::pageCount() const noexcept {
    return impl_->pages.size();
}

std::vector<std::uint8_t> PdfDocument::finalize() const {
    PdfSerializer serializer(impl_->options, impl_->fonts, impl_->pages);
    return serializer.serialize();
}

bool PdfDocument::writeToFile(const std::filesystem::path& path, std::string* error) const {
    const ByteVec bytes = finalize();
    const std::string_view view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return core::AtomicFile::write(path, view, error, true);
}

} // namespace nuski::pdf
