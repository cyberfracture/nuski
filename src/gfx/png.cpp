// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gfx/image.h"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace nuski::gfx {
namespace {

using Byte = std::uint8_t;
using Bytes = std::span<const Byte>;
using Buffer = std::vector<Byte>;
constexpr std::array<Byte, 8> signature{137, 80, 78, 71, 13, 10, 26, 10};
constexpr std::size_t maxEncodePixels = 16 * 1024 * 1024;
constexpr std::size_t maxDecodeBytes = 128 * 1024 * 1024;

std::uint32_t be32(Bytes bytes) {
    return (std::uint32_t(bytes[0]) << 24) | (std::uint32_t(bytes[1]) << 16) |
           (std::uint32_t(bytes[2]) << 8) | bytes[3];
}

unsigned be16(Bytes bytes) {
    return (unsigned(bytes[0]) << 8) | bytes[1];
}

constexpr std::uint32_t crcEntry(std::uint32_t crc) {
    for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
    return crc;
}

constexpr auto crcTable() {
    std::array<std::uint32_t, 256> table{};
    for (unsigned i = 0; i < table.size(); ++i) table[i] = crcEntry(i);
    return table;
}

std::uint32_t crc32(Bytes bytes) {
    static constexpr auto table = crcTable();
    std::uint32_t crc = 0xffffffffu;
    for (auto byte : bytes) crc = (crc >> 8) ^ table[(crc ^ byte) & 255];
    return ~crc;
}

std::uint32_t adler32(Bytes bytes) {
    unsigned a = 1, b = 0;
    for (auto byte : bytes) {
        a = (a + byte) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

class BitReader {
public:
    explicit BitReader(Bytes bytes) : bytes_(bytes) {}

    unsigned read(unsigned count) {
        while (available_ < count) {
            if (offset_ == bytes_.size()) {
                failed_ = true;
                return 0;
            }
            buffer_ |= unsigned(bytes_[offset_++]) << available_;
            available_ += 8;
        }
        const unsigned value = buffer_ & ((1u << count) - 1);
        buffer_ >>= count;
        available_ -= count;
        return value;
    }

    void align() { read(available_ % 8); }
    bool failed() const { return failed_; }
    bool exhausted() const { return !failed_ && offset_ == bytes_.size() && available_ < 8; }

private:
    Bytes bytes_;
    std::size_t offset_{};
    unsigned buffer_{}, available_{};
    bool failed_{};
};

struct Huffman {
    std::array<unsigned, 16> counts{};
    std::array<unsigned, 288> symbols{};
    unsigned maxLength{};

    bool build(Bytes lengths, bool allowSingle = false, bool allowEmpty = false);
    bool setOffsets(std::array<unsigned, 16>& offsets, bool allowSingle) const;
    int decode(BitReader& input) const;
};

bool Huffman::setOffsets(std::array<unsigned, 16>& offsets, bool allowSingle) const {
    int open = 1;
    for (unsigned bits = 1; bits <= maxLength; ++bits) {
        open = 2 * open - int(counts[bits]);
        if (open < 0) return false;
        offsets[bits] = offsets[bits - 1] + counts[bits - 1];
    }
    return open == 0 || (allowSingle && maxLength == 1);
}

bool Huffman::build(Bytes lengths, bool allowSingle, bool allowEmpty) {
    std::array<unsigned, 16> offsets{};
    for (auto length : lengths) {
        if (length == 0) continue;
        ++counts[length];
        maxLength = std::max(maxLength, unsigned(length));
    }
    if (maxLength == 0) return allowEmpty;
    if (!setOffsets(offsets, allowSingle)) return false;
    for (unsigned symbol = 0; symbol < lengths.size(); ++symbol) {
        if (auto bits = lengths[symbol]) symbols[offsets[bits]++] = symbol;
    }
    return true;
}

int Huffman::decode(BitReader& input) const {
    unsigned code = 0, first = 0, index = 0;
    for (unsigned bits = 1; bits <= maxLength; ++bits) {
        code = (code << 1) | input.read(1);
        if (input.failed()) return -1;
        const unsigned count = counts[bits];
        if (code >= first && code - first < count) return int(symbols[index + code - first]);
        index += count;
        first = (first + count) << 1;
    }
    return -1;
}

struct Codes {
    Huffman literals, distances;
};

Codes fixedCodes() {
    std::array<Byte, 288> lengths{};
    std::fill_n(lengths.begin(), 144, Byte{8});
    std::fill_n(lengths.begin() + 144, 112, Byte{9});
    std::fill_n(lengths.begin() + 256, 24, Byte{7});
    std::fill_n(lengths.begin() + 280, 8, Byte{8});
    std::array<Byte, 32> distanceLengths{};
    distanceLengths.fill(5);
    Codes result;
    result.literals.build(lengths);
    result.distances.build(distanceLengths);
    return result;
}

bool runLengths(BitReader& input, const Huffman& codes, std::span<Byte> lengths) {
    for (std::size_t i = 0; i < lengths.size();) {
        const int code = codes.decode(input);
        if (code < 0) return false;
        if (code < 16) {
            lengths[i++] = Byte(code);
            continue;
        }
        if (code == 16 && i == 0) return false;
        constexpr unsigned extra[]{2, 3, 7}, base[]{3, 3, 11};
        const unsigned count = base[code - 16] + input.read(extra[code - 16]);
        if (count > lengths.size() - i || input.failed()) return false;
        const Byte value = code == 16 ? lengths[i - 1] : 0;
        std::fill_n(lengths.begin() + i, count, value);
        i += count;
    }
    return true;
}

bool dynamicCodes(BitReader& input, Codes& codes) {
    const unsigned literals = 257 + input.read(5);
    const unsigned distances = 1 + input.read(5);
    const unsigned count = 4 + input.read(4);
    if (literals > 286 || input.failed()) return false;

    constexpr unsigned order[]{16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    std::array<Byte, 19> lengths{};
    for (unsigned i = 0; i < count; ++i) lengths[order[i]] = Byte(input.read(3));
    Huffman lengthsCode;
    if (!lengthsCode.build(lengths)) return false;

    std::array<Byte, 318> decoded{};
    if (!runLengths(input, lengthsCode, std::span(decoded).first(literals + distances))) return false;
    return decoded[256] != 0 &&
           codes.literals.build(Bytes(decoded).first(literals), true) &&
           codes.distances.build(Bytes(decoded).subspan(literals, distances), true, true);
}

constexpr unsigned lengthBase[]{3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr unsigned lengthExtra[]{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};

unsigned readDistance(BitReader& input, const Huffman& codes) {
    const int code = codes.decode(input);
    if (code < 0 || code >= 30) return 0;
    if (code < 4) return unsigned(code + 1);
    const unsigned bits = unsigned(code / 2 - 1);
    return (unsigned(2 + code % 2) << bits) + 1 + input.read(bits);
}

struct Inflate {
    BitReader input;
    Buffer& output;
    std::size_t limit;
    unsigned window;

    bool stored();
    bool compressed(const Codes& codes);
    bool copyMatch(int code, const Huffman& distances);
    bool block(unsigned type);
};

bool Inflate::stored() {
    input.align();
    const unsigned length = input.read(16);
    if ((length ^ input.read(16)) != 0xffff || length > limit - output.size()) return false;
    for (unsigned i = 0; i < length; ++i) output.push_back(Byte(input.read(8)));
    return !input.failed();
}

bool Inflate::copyMatch(int code, const Huffman& distances) {
    if (code >= 286) return false;
    const unsigned index = unsigned(code - 257);
    const unsigned length = lengthBase[index] + input.read(lengthExtra[index]);
    const unsigned distance = readDistance(input, distances);
    if (!distance || distance > output.size() || distance > window ||
        length > limit - output.size() || input.failed()) return false;

    for (unsigned i = 0; i < length; ++i) output.push_back(output[output.size() - distance]);
    return true;
}

bool Inflate::compressed(const Codes& codes) {
    for (;;) {
        const int code = codes.literals.decode(input);
        if (code < 0) return false;
        if (code == 256) return true;
        if (code < 256) {
            if (output.size() == limit) return false;
            output.push_back(Byte(code));
        } else if (!copyMatch(code, codes.distances)) {
            return false;
        }
    }
}

bool Inflate::block(unsigned type) {
    if (type == 0) return stored();
    if (type == 1) {
        static const auto fixed = fixedCodes();
        return compressed(fixed);
    }
    Codes dynamic;
    return type == 2 && dynamicCodes(input, dynamic) && compressed(dynamic);
}

bool validZlibHeader(Bytes input) {
    return input.size() >= 6 && (input[0] & 15) == 8 && (input[0] >> 4) <= 7 &&
           be16(input) % 31 == 0 && (input[1] & 32) == 0;
}

Buffer inflate(Bytes input, std::size_t expected) {
    if (!validZlibHeader(input)) return {};
    Buffer result;
    result.reserve(expected);
    Inflate stream{BitReader(input.subspan(2, input.size() - 6)), result, expected,
                   256u << (input[0] >> 4)};
    bool last;
    do {
        last = stream.input.read(1) != 0;
        if (!stream.block(stream.input.read(2))) return {};
    } while (!last);
    if (!stream.input.exhausted() || result.size() != expected || adler32(result) != be32(input.last(4)))
        return {};
    return result;
}

constexpr std::uint32_t tag(char a, char b, char c, char d) {
    return (std::uint32_t(a) << 24) | (std::uint32_t(b) << 16) |
           (std::uint32_t(c) << 8) | std::uint32_t(d);
}

constexpr auto ihdr = tag('I', 'H', 'D', 'R'), plte = tag('P', 'L', 'T', 'E');
constexpr auto idat = tag('I', 'D', 'A', 'T'), iend = tag('I', 'E', 'N', 'D');
constexpr auto trns = tag('t', 'R', 'N', 'S');
constexpr unsigned channelCounts[]{1, 0, 3, 1, 2, 0, 4};

struct PngData {
    unsigned width{}, height{}, type{}, channels{}, depth{};
    bool interlaced{}, foundPixels{}, finishedPixels{}, seenTransparency{};
    std::vector<Rgba8> palette;
    std::array<unsigned, 3> transparent{};
    Buffer compressed;

    std::size_t rowBytes(unsigned columns) const {
        return std::size_t((std::uint64_t(columns) * channels * depth + 7) / 8);
    }
    bool header(Bytes chunk);
    bool setPalette(Bytes chunk);
    bool setPaletteTransparency(Bytes chunk);
    bool setTransparency(Bytes chunk);
    bool consume(std::uint32_t kind, Bytes chunk);
};

bool validDecodeSize(unsigned width, unsigned height) {
    return width != 0 && height != 0 && width <= 32768 && height <= 32768 &&
           std::uint64_t(width) * height <= 25'000'000;
}

bool validDepth(unsigned type, unsigned depth) {
    if (depth == 8) return true;
    if (depth == 16) return type != 3;
    return (type == 0 || type == 3) && (depth == 1 || depth == 2 || depth == 4);
}

bool PngData::header(Bytes chunk) {
    if (chunk.size() != 13 || chunk[9] > 6) return false;
    width = be32(chunk);
    height = be32(chunk.subspan(4));
    depth = chunk[8];
    type = chunk[9];
    channels = channelCounts[type];
    interlaced = chunk[12] == 1;
    return validDecodeSize(width, height) && channels != 0 && validDepth(type, depth) &&
           chunk[10] == 0 && chunk[11] == 0 && chunk[12] <= 1;
}

bool PngData::setPalette(Bytes chunk) {
    if (foundPixels || seenTransparency || !palette.empty() || type == 0 || type == 4) return false;
    const unsigned entries = std::min(256u, 1u << depth);
    if (chunk.empty() || chunk.size() > entries * 3 || chunk.size() % 3 != 0) return false;
    for (std::size_t i = 0; i < chunk.size(); i += 3)
        palette.push_back({chunk[i], chunk[i + 1], chunk[i + 2], 255});
    return true;
}

bool PngData::setPaletteTransparency(Bytes chunk) {
    if (chunk.empty() || chunk.size() > palette.size()) return false;
    for (std::size_t i = 0; i < chunk.size(); ++i) palette[i].a = chunk[i];
    return true;
}

bool PngData::setTransparency(Bytes chunk) {
    if (foundPixels || seenTransparency) return false;
    seenTransparency = true;
    if (type == 3) return setPaletteTransparency(chunk);
    if (type != 0 && type != 2) return false;
    if (chunk.size() != channels * 2) return false;
    for (unsigned i = 0; i < channels; ++i) transparent[i] = be16(chunk.subspan(i * 2));
    return true;
}

bool PngData::consume(std::uint32_t kind, Bytes chunk) {
    if (channels == 0) return kind == ihdr && header(chunk);
    if (kind == idat) {
        if (finishedPixels || (type == 3 && palette.empty())) return false;
        foundPixels = true;
        compressed.insert(compressed.end(), chunk.begin(), chunk.end());
        return true;
    }
    finishedPixels = foundPixels;
    if (kind == plte) return setPalette(chunk);
    if (kind == trns) return setTransparency(chunk);
    return (kind & 0x20000000u) != 0; // Unknown ancillary chunk.
}

bool validSignature(Bytes bytes) {
    return bytes.size() >= signature.size() && bytes.size() <= maxDecodeBytes &&
           std::equal(signature.begin(), signature.end(), bytes.begin());
}

bool readChunk(Bytes& bytes, std::uint32_t& kind, Bytes& body) {
    const auto length = std::size_t(be32(bytes));
    if (length > bytes.size() - 12) return false;
    if (crc32(bytes.subspan(4, length + 4)) != be32(bytes.subspan(8 + length))) return false;
    kind = be32(bytes.subspan(4));
    body = bytes.subspan(8, length);
    bytes = bytes.subspan(length + 12);
    return true;
}

bool parsePng(Bytes bytes, PngData& png) {
    if (!validSignature(bytes)) return false;
    bytes = bytes.subspan(signature.size());
    while (bytes.size() >= 12) {
        std::uint32_t kind{};
        Bytes chunk;
        if (!readChunk(bytes, kind, chunk)) return false;
        if (kind == iend) return png.foundPixels && chunk.empty() && bytes.empty();
        if (!png.consume(kind, chunk)) return false;
    }
    return false;
}

unsigned paeth(unsigned a, unsigned b, unsigned c) {
    const int pa = std::abs(int(b) - int(c));
    const int pb = std::abs(int(a) - int(c));
    const int pc = std::abs(int(a) + int(b) - 2 * int(c));
    if (pa <= pb && pa <= pc) return a;
    return pb <= pc ? b : c;
}

unsigned predictor(Byte filter, unsigned a, unsigned b, unsigned c) {
    switch (filter) {
    case 1: return a;
    case 2: return b;
    case 3: return (a + b) / 2;
    case 4: return paeth(a, b, c);
    default: return 0;
    }
}

bool unfilter(Byte filter, std::span<Byte> row, Bytes previous, unsigned stride) {
    if (filter > 4) return false;
    for (std::size_t i = 0; i < row.size(); ++i) {
        const unsigned left = i >= stride ? row[i - stride] : 0;
        const unsigned topLeft = i >= stride ? previous[i - stride] : 0;
        row[i] = Byte(row[i] + predictor(filter, left, previous[i], topLeft));
    }
    return true;
}

unsigned sample(Bytes row, unsigned index, unsigned depth) {
    if (depth == 8) return row[index];
    if (depth == 16) return be16(row.subspan(index * 2));
    const unsigned bit = index * depth;
    return (row[bit / 8] >> (8 - depth - bit % 8)) & ((1u << depth) - 1);
}

Rgba8 grayPixel(const PngData& png, Bytes row, unsigned x) {
    const unsigned value = sample(row, x, png.depth);
    const bool transparent = png.seenTransparency && value == png.transparent[0];
    const Byte gray = png.depth == 16 ? Byte(value >> 8) : Byte(value * 255 / ((1u << png.depth) - 1));
    return {gray, gray, gray, Byte(transparent ? 0 : 255)};
}

Rgba8 rgbPixel(const PngData& png, Bytes row, unsigned x) {
    const unsigned i = x * 3;
    const unsigned r = sample(row, i, png.depth);
    const unsigned g = sample(row, i + 1, png.depth);
    const unsigned b = sample(row, i + 2, png.depth);
    const bool transparent = png.seenTransparency && std::array{r, g, b} == png.transparent;
    const unsigned shift = png.depth - 8;
    return {Byte(r >> shift), Byte(g >> shift), Byte(b >> shift), Byte(transparent ? 0 : 255)};
}

Rgba8 alphaPixel(const PngData& png, Bytes row, unsigned x) {
    const unsigned step = png.depth / 8;
    const auto pixel = row.subspan(x * png.channels * step);
    if (png.type == 4) return {pixel[0], pixel[0], pixel[0], pixel[step]};
    return {pixel[0], pixel[step], pixel[2 * step], pixel[3 * step]};
}

bool expandPixel(const PngData& png, Bytes row, unsigned x, Byte* dest) {
    Rgba8 color;
    switch (png.type) {
    case 0: color = grayPixel(png, row, x); break;
    case 2: color = rgbPixel(png, row, x); break;
    case 3: {
        const auto index = sample(row, x, png.depth);
        if (index >= png.palette.size()) return false;
        color = png.palette[index];
        break;
    }
    default: color = alphaPixel(png, row, x); break;
    }
    dest[0] = color.r;
    dest[1] = color.g;
    dest[2] = color.b;
    dest[3] = color.a;
    return true;
}

struct Pass {
    unsigned x, y, dx, dy;

    unsigned columns(unsigned width) const { return width > x ? (width - x + dx - 1) / dx : 0; }
    unsigned rows(unsigned height) const { return height > y ? (height - y + dy - 1) / dy : 0; }
};

constexpr Pass adam7[]{{0, 0, 8, 8}, {4, 0, 8, 8}, {0, 4, 4, 8}, {2, 0, 4, 4},
                       {0, 2, 2, 4}, {1, 0, 2, 2}, {0, 1, 1, 2}};
constexpr Pass fullImage[]{ {0, 0, 1, 1} };

std::size_t passBytes(const PngData& png, Pass pass) {
    const auto width = pass.columns(png.width);
    if (width == 0) return 0;
    return pass.rows(png.height) * (png.rowBytes(width) + 1);
}

bool expandPass(const PngData& png, Image& image, std::span<Byte> data, Pass pass) {
    const auto width = pass.columns(png.width);
    const auto rowBytes = png.rowBytes(width);
    const auto filterStride = std::max(1u, png.channels * png.depth / 8);
    Buffer zeroRow(rowBytes);
    Bytes previous = zeroRow;
    for (unsigned y = pass.y; y < png.height; y += pass.dy) {
        auto row = data.subspan(1, rowBytes);
        if (!unfilter(data.front(), row, previous, filterStride)) return false;
        for (unsigned i = 0; i < width; ++i) {
            auto* dest = image.pixels.data() + (std::size_t(y) * png.width + pass.x + i * pass.dx) * 4;
            if (!expandPixel(png, row, i, dest)) return false;
        }
        previous = row;
        data = data.subspan(rowBytes + 1);
    }
    return true;
}

void append32(Buffer& out, std::uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(Byte(value >> shift));
}

void appendChunk(Buffer& out, std::uint32_t kind, Bytes bytes) {
    append32(out, std::uint32_t(bytes.size()));
    const auto start = out.size();
    append32(out, kind);
    out.insert(out.end(), bytes.begin(), bytes.end());
    append32(out, crc32(Bytes(out).subspan(start)));
}

Buffer deflateStored(Bytes bytes) {
    Buffer out{0x78, 0x01};
    const auto checksum = adler32(bytes);
    while (!bytes.empty()) {
        const auto n = std::min<std::size_t>(65535, bytes.size());
        const auto complement = n ^ 0xffff;
        out.insert(out.end(), {Byte(n == bytes.size()), Byte(n), Byte(n >> 8),
                               Byte(complement), Byte(complement >> 8)});
        out.insert(out.end(), bytes.begin(), bytes.begin() + n);
        bytes = bytes.subspan(n);
    }
    append32(out, checksum);
    return out;
}

} // namespace

std::optional<Image> decodePng(Bytes bytes) {
    PngData png;
    if (!parsePng(bytes, png)) return {};
    const auto passes = png.interlaced ? std::span<const Pass>(adam7) : std::span<const Pass>(fullImage);
    std::uint64_t expected = 0;
    for (auto pass : passes) expected += passBytes(png, pass);
    if (expected > maxDecodeBytes) return {};
    auto data = inflate(png.compressed, std::size_t(expected));
    if (data.empty()) return {};

    Image image{png.width, png.height, Buffer(std::size_t(png.width) * png.height * 4)};
    std::size_t offset = 0;
    for (auto pass : passes) {
        const auto size = passBytes(png, pass);
        if (size != 0 && !expandPass(png, image, std::span(data).subspan(offset, size), pass)) return {};
        offset += size;
    }
    return image;
}

std::vector<Byte> encodePng(const Image& image) {
    const auto stride = std::size_t(image.width) * 4;
    if (!image.width || !image.height || image.width > maxEncodePixels / image.height ||
        image.pixels.size() != stride * image.height) return {};

    Buffer scanlines;
    scanlines.reserve((stride + 1) * image.height);
    for (unsigned y = 0; y < image.height; ++y) {
        const auto row = Bytes(image.pixels).subspan(y * stride, stride);
        scanlines.push_back(0);
        scanlines.insert(scanlines.end(), row.begin(), row.end());
    }
    Buffer header;
    append32(header, image.width);
    append32(header, image.height);
    header.insert(header.end(), {8, 6, 0, 0, 0});
    Buffer png(signature.begin(), signature.end());
    appendChunk(png, ihdr, header);
    appendChunk(png, idat, deflateStored(scanlines));
    appendChunk(png, iend, {});
    return png;
}

} // namespace nuski::gfx
