// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gfx/image.h"

#include <algorithm>
#include <array>
#include <cstddef>

namespace nuski::gfx {
namespace {

using Byte = std::uint8_t;
using Bytes = std::span<const Byte>;

struct InvalidGif {};

void require(bool valid) {
    if (!valid) throw InvalidGif{};
}

struct Reader {
    Bytes data;

    Bytes take(std::size_t count) {
        require(count <= data.size());
        auto result = data.first(count);
        data = data.subspan(count);
        return result;
    }

    unsigned byte() { return take(1)[0]; }
    unsigned word() {
        auto b = take(2);
        return b[0] + 256u * b[1];
    }

    Bytes table(unsigned flags) {
        if (!(flags & 0x80)) return {};
        return take(6u << (flags & 7));
    }

    void skipSubBlocks() {
        while (auto length = byte()) take(length);
    }

    // A graphic control extension applies to the next rendering block.
    int extensions() {
        int transparent = -1;
        while (true) {
            const auto marker = byte();
            if (marker == 0x2c) return transparent;
            require(marker == 0x21);
            const auto label = byte();
            if (label == 0xf9) {
                require(byte() == 4);
                const auto control = take(4);
                transparent = (control[0] & 1) ? int(control[3]) : -1;
                require(byte() == 0);
            } else {
                if (label == 0x01) transparent = -1; // Plain text.
                skipSubBlocks();
            }
        }
    }
};

// Codes are little-endian and may straddle data sub-blocks.
struct Codes {
    Reader& reader;
    Bytes block{};
    unsigned bits{}, available{};

    unsigned read(unsigned width) {
        while (available < width) {
            if (block.empty()) {
                block = reader.take(reader.byte());
                require(!block.empty());
            }
            bits |= unsigned(block.front()) << available;
            block = block.subspan(1);
            available += 8;
        }
        const unsigned code = bits & ((1u << width) - 1);
        bits >>= width;
        available -= width;
        return code;
    }

    void finish() {
        // take() already advanced the reader past any padding after the end code.
        block = {};
        reader.skipSubBlocks();
        // Only the first frame is decoded. A following frame or extension
        // may begin here instead of the trailer.
        const auto next = reader.byte();
        require(next == 0x3b || next == 0x21 || next == 0x2c);
    }
};

struct Frame {
    Image& image;
    unsigned left, top, width, height;
    Bytes palette;
    int transparent;
    bool interlaced;
    unsigned x{}, y{}, pass{};

    void advanceRow() {
        constexpr unsigned starts[]{0, 4, 2, 1};
        constexpr unsigned steps[]{8, 8, 4, 2};
        x = 0;
        if (!interlaced) {
            ++y;
            return;
        }
        y += steps[pass];
        while (y >= height && pass < 3) y = starts[++pass];
    }

    void emit(Byte index) {
        require(y < height && index * 3u < palette.size());
        const auto offset = (std::size_t(top + y) * image.width + left + x) * 4;
        auto* pixel = image.pixels.data() + offset;
        std::copy_n(palette.data() + 3 * index, 3, pixel);
        pixel[3] = index == transparent ? 0 : 255;
        if (++x == width) advanceRow();
    }
};

struct Dictionary {
    static constexpr unsigned capacity = 4096;
    std::array<std::uint16_t, capacity> prefix{};
    std::array<Byte, capacity> suffix{}, stack{};
    unsigned clear, width{}, next{}, previous{};

    void reset(unsigned minimum) {
        clear = 1u << minimum;
        width = minimum + 1;
        next = clear + 2;
        previous = clear;
    }

    Byte expand(unsigned code, Frame& frame) {
        unsigned count = 0;
        // Each prefix points to a strictly older entry, so the chain
        // including its final literal fits in the fixed-size stack.
        while (code >= clear) {
            stack[count++] = suffix[code];
            code = prefix[code];
        }
        frame.emit(Byte(code));
        while (count) frame.emit(stack[--count]);
        return Byte(code);
    }

    void output(unsigned code, Frame& frame) {
        require(code <= next);
        const bool pending = code == next;
        require(!pending || previous != clear);
        // The as-yet undefined code is the previous string plus its first byte.
        const Byte first = expand(pending ? previous : code, frame);
        if (pending) frame.emit(first);
        if (previous != clear && next < capacity) {
            prefix[next] = std::uint16_t(previous);
            suffix[next++] = first;
            if (next == (1u << width) && width < 12) ++width;
        }
        previous = code;
    }
};

void decodePixels(Reader& reader, Frame& frame, unsigned minimum) {
    Codes codes{reader};
    Dictionary dict{};
    dict.reset(minimum);
    while (true) {
        const unsigned code = codes.read(dict.width);
        if (code == dict.clear + 1) break;
        if (code == dict.clear) dict.reset(minimum);
        else dict.output(code, frame);
    }
    require(frame.y >= frame.height);
    codes.finish();
}

void fillBackground(Image& image, Bytes palette, unsigned background) {
    if (background * 3 >= palette.size()) return;
    const auto color = palette.subspan(background * 3, 3);
    for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
        std::copy_n(color.data(), 3, image.pixels.data() + i);
        image.pixels[i + 3] = 255;
    }
}

void firstFrame(Reader& reader, Image& image) {
    const unsigned flags = reader.byte(), background = reader.byte();
    reader.byte(); // Pixel aspect ratio.
    const auto colors = reader.table(flags);
    const int transparent = reader.extensions();
    const unsigned left = reader.word(), top = reader.word();
    const unsigned width = reader.word(), height = reader.word();
    require(width && height && left + width <= image.width && top + height <= image.height);
    const unsigned descriptor = reader.byte();
    const auto local = reader.table(descriptor);
    Frame frame{image, left, top, width, height, local.empty() ? colors : local,
                transparent, (descriptor & 0x40) != 0};
    const auto minimum = reader.byte();
    require(!frame.palette.empty() && minimum >= 2 && minimum <= 8);
    if (transparent >= int(frame.palette.size() / 3)) frame.transparent = -1;
    image.pixels.resize(std::size_t(image.width) * image.height * 4);
    if (frame.transparent < 0 && std::uint64_t(width) * height != image.pixels.size() / 4)
        fillBackground(image, colors, background);
    decodePixels(reader, frame, minimum);
}

} // namespace

std::optional<Image> decodeGif(Bytes gif, std::uint32_t maxSide, std::uint64_t maxPixels) {
    try {
        Reader reader{gif};
        auto signature = reader.take(6);
        const std::string_view version(reinterpret_cast<const char*>(signature.data()), 6);
        require(version == "GIF87a" || version == "GIF89a");
        Image image{reader.word(), reader.word(), {}};
        const auto pixels = std::uint64_t(image.width) * image.height;
        require(pixels && pixels <= maxPixels && pixels <= image.pixels.max_size() / 4);
        require(image.width <= maxSide && image.height <= maxSide);
        firstFrame(reader, image);
        return image;
    } catch (const InvalidGif&) {
        return {};
    }
}

} // namespace nuski::gfx
