// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gfx/image.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>

namespace nuski::gfx {
namespace {

using Byte = std::uint8_t;
using Bytes = std::span<const Byte>;

unsigned le16(Bytes b, std::size_t offset) {
    return b[offset] + 256u * b[offset + 1];
}

std::uint32_t le32(Bytes b, std::size_t offset) {
    return le16(b, offset) | (std::uint32_t(le16(b, offset + 2)) << 16);
}

unsigned be16(Bytes b, std::size_t offset) {
    return b[offset] * 256u + b[offset + 1];
}

std::uint32_t be32(Bytes b, std::size_t offset) {
    return (std::uint32_t(be16(b, offset)) << 16) | be16(b, offset + 2);
}

struct Dimensions {
    unsigned width{}, height{};
    bool operator==(const Dimensions&) const = default;
};

struct Limits {
    std::uint32_t side;
    std::uint64_t pixels;

    bool accepts(Dimensions size) const {
        const auto count = std::uint64_t(size.width) * size.height;
        return count && size.width <= side && size.height <= side && count <= pixels &&
               count <= std::vector<Byte>().max_size() / 4;
    }
};

Dimensions pngSize(Bytes data) {
    constexpr std::array<Byte, 8> signature{137, 80, 78, 71, 13, 10, 26, 10};
    if (data.size() < 24 || !std::equal(signature.begin(), signature.end(), data.begin())) return {};
    return {be32(data, 16), be32(data, 20)};
}

bool jpegMarker(Bytes& data) {
    if (data.empty() || data[0] != 255) return false;
    while (!data.empty() && data[0] == 255) data = data.subspan(1);
    return data.size() >= 3;
}

// Read only marker lengths up to the baseline or progressive frame header.
// The existing JPEG decoder validates the complete stream.
Dimensions jpegSize(Bytes data) {
    data = data.subspan(2);
    for (unsigned n = 0; n < 4096 && jpegMarker(data); ++n) {
        const unsigned length = be16(data, 1);
        if (length < 2 || length >= data.size()) return {};
        if (data[0] == 0xc0 || data[0] == 0xc2) {
            if (length < 7) return {};
            return {be16(data, 6), be16(data, 4)};
        }
        data = data.subspan(1 + length);
    }
    return {};
}

struct Channel {
    std::uint32_t mask{}, maximum{};
    unsigned shift{};

    bool set(std::uint32_t bits, std::uint32_t& used) {
        if (!bits || (bits & used)) return false;
        used |= bits;
        mask = bits;
        shift = unsigned(std::countr_zero(mask));
        maximum = mask >> shift;
        return (maximum & (maximum + 1u)) == 0; // Contiguous bits.
    }

    Byte sample(std::uint32_t pixel) const {
        if (!mask) return 255;
        const auto value = (pixel & mask) >> shift;
        return Byte((std::uint64_t(value) * 255 + maximum / 2) / maximum);
    }
};

struct Dib {
    static constexpr std::uint32_t bitfields = 3, alphaBitfields = 6;
    Dimensions size;
    unsigned depth{};
    std::uint32_t compression{};
    bool topDown{};
    Channel red, green, blue, alpha;
    Bytes palette, rows, mask;
    std::size_t stride{}, maskStride{};

    bool header(Bytes dib, bool icon, Limits limits);
    bool setMasks(Bytes dib, bool hasAlpha);
    bool channels(Bytes dib, std::size_t& offset);
    bool format(Bytes dib, std::size_t& offset, bool icon);
    bool setRows(Bytes dib, std::size_t pixelOffset, bool icon);
    bool layout(Bytes dib, std::size_t pixelOffset, Dimensions icon, Limits limits);
    bool readPixel(Bytes row, unsigned x, Byte* out) const;
    bool readRow(unsigned y, Byte* out) const;
    bool needsOpaqueAlpha(const Image& image) const;
    void applyMask(Image& image, bool opaque) const;
    std::optional<Image> decode() const;
};

bool Dib::header(Bytes dib, bool icon, Limits limits) {
    if (dib.size() < 40 || le16(dib, 12) != 1) return false;
    const auto width = std::int32_t(le32(dib, 4));
    const auto height = std::int32_t(le32(dib, 8));
    if (width <= 0 || (icon && height % 2)) return false;
    topDown = height < 0;
    const auto rowsHigh = topDown ? -std::int64_t(height) : height;
    size = {unsigned(width), unsigned(rowsHigh / (icon ? 2 : 1))};
    depth = le16(dib, 14);
    compression = le32(dib, 16);
    return limits.accepts(size);
}

bool Dib::channels(Bytes dib, std::size_t& offset) {
    if (depth != 24 && depth != 32) return false;
    if (compression == 0) return true;
    if (compression != bitfields && compression != alphaBitfields) return false;
    // BI_BITFIELDS with a 40-byte header has exactly three external masks.
    // Padding or a color table may follow them before the pixel array.
    const bool hasAlpha = offset >= 56 || compression == alphaBitfields;
    offset = std::max<std::size_t>(offset, hasAlpha ? 56 : 52);
    if (offset > dib.size()) return false;
    return setMasks(dib, hasAlpha);
}

bool Dib::setMasks(Bytes dib, bool hasAlpha) {
    std::uint32_t used = depth == 24 ? 0xff000000u : 0;
    if (!red.set(le32(dib, 40), used) || !green.set(le32(dib, 44), used) ||
        !blue.set(le32(dib, 48), used)) return false;
    const auto a = hasAlpha ? le32(dib, 52) : 0;
    return a ? alpha.set(a, used) : compression != alphaBitfields;
}

bool readPalette(Bytes dib, unsigned depth, std::size_t& offset, Bytes& palette) {
    if (depth != 1 && depth != 4 && depth != 8) return false;
    const unsigned used = le32(dib, 32);
    const unsigned count = used ? used : (1u << depth);
    if (count > (1u << depth) || count * 4 > dib.size() - offset) return false;
    palette = dib.subspan(offset, count * 4);
    offset += count * 4;
    return true;
}

bool validHeaderSize(std::size_t length) {
    return length == 40 || length == 52 || length == 56 || length == 108 || length == 124;
}

bool Dib::format(Bytes dib, std::size_t& offset, bool icon) {
    if (!validHeaderSize(offset) || offset > dib.size()) return false;
    if (depth > 8) return channels(dib, offset);
    return icon && compression == 0 && readPalette(dib, depth, offset, palette);
}

bool Dib::layout(Bytes dib, std::size_t pixelOffset, Dimensions icon, Limits limits) {
    if (!header(dib, icon.width != 0, limits)) return false;
    std::size_t offset = le32(dib, 0);
    if (icon.width && size != icon) return false;
    if (!format(dib, offset, icon.width != 0)) return false;
    if (icon.width) return setRows(dib, offset, true);
    return pixelOffset >= offset && setRows(dib, pixelOffset, false);
}

bool Dib::setRows(Bytes dib, std::size_t pixelOffset, bool icon) {
    if (pixelOffset > dib.size()) return false;
    const auto bytesPerRow = ((std::uint64_t(size.width) * depth + 31) / 32) * 4;
    if (bytesPerRow > (dib.size() - pixelOffset) / size.height) return false;
    stride = std::size_t(bytesPerRow);
    rows = dib.subspan(pixelOffset, stride * size.height);
    if (!icon) return true;
    maskStride = ((size.width + 31) / 32) * 4;
    mask = dib.subspan(pixelOffset + rows.size());
    return maskStride <= mask.size() / size.height;
}

bool Dib::readPixel(Bytes row, unsigned x, Byte* out) const {
    if (!palette.empty()) {
        const unsigned bit = x * depth;
        const unsigned index = (row[bit / 8] >> (8 - depth - bit % 8)) & ((1u << depth) - 1);
        if (index * 4 >= palette.size()) return false;
        out[0] = palette[index * 4 + 2];
        out[1] = palette[index * 4 + 1];
        out[2] = palette[index * 4];
        out[3] = 255;
        return true;
    }
    const auto offset = std::size_t(x) * (depth / 8);
    const auto p = row.subspan(offset);
    if (compression != 0) {
        const auto value = depth == 32 ? le32(p, 0) : le16(p, 0) | (unsigned(p[2]) << 16);
        out[0] = red.sample(value);
        out[1] = green.sample(value);
        out[2] = blue.sample(value);
        out[3] = alpha.sample(value);
    } else {
        out[0] = p[2];
        out[1] = p[1];
        out[2] = p[0];
        out[3] = depth == 32 ? p[3] : 255;
    }
    return true;
}

bool Dib::readRow(unsigned y, Byte* out) const {
    const auto row = rows.subspan((topDown ? y : size.height - y - 1) * stride, stride);
    for (unsigned x = 0; x < size.width; ++x, out += 4)
        if (!readPixel(row, x, out)) return false;
    return true;
}

bool Dib::needsOpaqueAlpha(const Image& image) const {
    if (depth != 32) return false;
    // Three RGB masks leave an icon's AND mask as its only alpha source.
    if (compression != 0) return !alpha.mask && !mask.empty();
    // Legacy BI_RGB writers often leave the entire reserved byte plane zero.
    for (std::size_t i = 3; i < image.pixels.size(); i += 4)
        if (image.pixels[i] != 0) return false;
    return true;
}

void Dib::applyMask(Image& image, bool opaque) const {
    auto* out = image.pixels.data();
    for (unsigned y = 0; y < size.height; ++y) {
        const auto row = (topDown ? y : size.height - y - 1) * maskStride;
        for (unsigned x = 0; x < size.width; ++x) {
            if (opaque) out[3] = 255;
            if (!mask.empty() && (mask[row + x / 8] & (0x80 >> (x % 8)))) out[3] = 0;
            out += 4;
        }
    }
}

std::optional<Image> Dib::decode() const {
    Image image{size.width, size.height, {}};
    image.pixels.resize(std::size_t(size.width) * size.height * 4);
    for (unsigned y = 0; y < size.height; ++y)
        if (!readRow(y, image.pixels.data() + std::size_t(y) * size.width * 4)) return {};
    // A real 32-bit alpha plane supersedes the legacy AND mask.
    const bool opaque = needsOpaqueAlpha(image);
    if (opaque || (depth < 32 && !mask.empty())) applyMask(image, opaque);
    return image;
}

struct IconEntry {
    Dimensions size;
    unsigned depth;
    Bytes data;

    unsigned area() const { return size.width * size.height; }
    std::optional<Image> decode(Limits limits) const {
        if (pngSize(data) == size) return decodePng(data);
        Dib dib;
        if (!dib.layout(data, 0, size, limits)) return {};
        return dib.decode();
    }
};

std::vector<IconEntry> candidates(Bytes ico, unsigned count, Limits limits) {
    std::vector<IconEntry> entries;
    const auto end = 6 + 16 * count;
    if (end > ico.size()) return {};
    for (unsigned i = 0; i < count; ++i) {
        const auto entry = ico.subspan(6 + i * 16, 16);
        const Dimensions size{entry[0] ? unsigned(entry[0]) : 256, entry[1] ? unsigned(entry[1]) : 256};
        const auto offset = le32(entry, 12), length = le32(entry, 8);
        if (offset < end || offset > ico.size() || length > ico.size() - offset) continue;
        if (limits.accepts(size)) entries.push_back({size, le16(entry, 6), ico.subspan(offset, length)});
    }
    std::stable_sort(entries.begin(), entries.end(), [](const IconEntry& a, const IconEntry& b) {
        return a.area() == b.area() ? a.depth > b.depth : a.area() > b.area();
    });
    return entries;
}

} // namespace

std::optional<Image> decodeBmp(Bytes bmp, std::uint32_t maxSide, std::uint64_t maxPixels) {
    if (bmp.size() < 14 || le16(bmp, 0) != 0x4d42) return {};
    const auto declared = le32(bmp, 2), offset = le32(bmp, 10);
    const std::size_t length = declared ? declared : bmp.size();
    if (length > bmp.size() || offset < 14 || offset > length) return {};
    Dib dib;
    if (!dib.layout(bmp.subspan(14, length - 14), offset - 14, {}, {maxSide, maxPixels})) return {};
    return dib.decode();
}

std::optional<Image> decodeIco(Bytes ico, std::uint32_t maxSide, std::uint64_t maxPixels) {
    if (ico.size() < 6 || le32(ico, 0) != 0x00010000) return {};
    const Limits limits{maxSide, maxPixels};
    for (const auto& entry : candidates(ico, le16(ico, 4), limits))
        if (auto image = entry.decode(limits)) return image;
    return {};
}

std::optional<Image> decodeImage(Bytes bytes, std::uint32_t maxSide, std::uint64_t maxPixels) {
    if (bytes.size() < 4) return {};
    const Limits limits{maxSide, maxPixels};
    if (le16(bytes, 0) == 0x4d42) return decodeBmp(bytes, maxSide, maxPixels);
    if (le32(bytes, 0) == 0x00010000) return decodeIco(bytes, maxSide, maxPixels);
    if (le32(bytes, 0) == 0x38464947) return decodeGif(bytes, maxSide, maxPixels);
    if (le16(bytes, 0) == 0xd8ff && limits.accepts(jpegSize(bytes))) return decodeJpeg(bytes);
    if (limits.accepts(pngSize(bytes))) return decodePng(bytes);
    return {};
}

} // namespace nuski::gfx
