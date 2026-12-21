// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/canvas/codecs.h>
#include <array>

namespace nuski::canvas {
namespace {
using Byte = std::uint8_t;
using Pixel = gfx::Rgba8;
using Bytes = std::span<const Byte>;
constexpr std::array<Byte, 8> endMarker{0, 0, 0, 0, 0, 0, 0, 1};
constexpr std::array<Byte, 4> magic{'q', 'o', 'i', 'f'};

unsigned hashPixel(Pixel c) { return (3 * c.r + 5 * c.g + 7 * c.b + 11 * c.a) & 63; }

unsigned bigEndian(Bytes b) { return (unsigned(b[0]) << 24) | (b[1] << 16) | (b[2] << 8) | b[3]; }

struct Decoder {
    Bytes data;
    Pixel color{0, 0, 0, 255};
    std::array<Pixel, 64> index{};
    unsigned run{};

    Byte pop() {
        auto b = data.front();
        data = data.subspan(1);
        return b;
    }
    bool literal(bool alpha) {
        if (data.size() < 3u + alpha) return false;
        color = {pop(), pop(), pop(), alpha ? pop() : color.a};
        return true;
    }
    void delta(int dr, int dg, int db) {
        color.r = static_cast<Byte>(color.r + dr);
        color.g = static_cast<Byte>(color.g + dg);
        color.b = static_cast<Byte>(color.b + db);
    }
    bool next() {
        if (run) {
            --run;
            return true;
        }
        if (data.empty()) return false;
        const int b = pop();
        if (b >= 254) return literal(b == 255);
        if (b < 64)
            color = index[b];
        else if (b < 128)
            delta(((b >> 4) & 3) - 2, ((b >> 2) & 3) - 2, (b & 3) - 2);
        else if (b < 192) {
            if (data.empty()) return false;
            const int dg = b - 160, d = pop();
            delta(dg + (d >> 4) - 8, dg, dg + (d & 15) - 8);
        } else
            run = b - 192;
        return true;
    }
};

struct Encoder {
    std::vector<Byte> data;
    Pixel prev{0, 0, 0, 255};
    std::array<Pixel, 64> index{};
    unsigned run{};

    void flush() {
        if (run) data.push_back(Byte(191 + run));
        run = 0;
    }
    void delta(Pixel p) {
        const int r = p.r - prev.r, g = p.g - prev.g, b = p.b - prev.b;
        if (std::min({r, g, b}) >= -2 && std::max({r, g, b}) <= 1)
            data.push_back(Byte(64 + (r + 2) * 16 + (g + 2) * 4 + b + 2));
        else if (g >= -32 && g <= 31 && std::min(r, b) - g >= -8 && std::max(r, b) - g <= 7)
            data.insert(data.end(), {Byte(g + 160), Byte((r - g + 8) * 16 + b - g + 8)});
        else
            data.insert(data.end(), {254, p.r, p.g, p.b});
    }
    void write(Pixel p) {
        if (p == prev) {
            if (++run == 62) flush();
            return;
        }
        flush();
        auto i = hashPixel(p);
        if (index[i] == p)
            data.push_back(Byte(i));
        else if (p.a != prev.a)
            data.insert(data.end(), {255, p.r, p.g, p.b, p.a});
        else
            delta(p);
        index[i] = prev = p;
    }
};
bool validHeader(Bytes data) {
    if (data.size() < 23 || !std::ranges::equal(data.first(4), magic)) return false;
    return data[12] >= 3 && data[12] <= 4 && data[13] <= 1;
}
} // namespace

std::vector<std::uint8_t> encodeQoi(const gfx::Image& image) {
    const auto w = image.width, h = image.height;
    if (!detail::validSize(w, h) || image.pixels.size() != w * h * 4) return {};
    Encoder encoder;
    encoder.data = {'q', 'o', 'i', 'f', 0, 0, Byte(w >> 8), Byte(w), 0, 0, Byte(h >> 8), Byte(h), 4, 0};
    auto& p = image.pixels;
    for (std::size_t i = 0; i < p.size(); i += 4) encoder.write({p[i], p[i + 1], p[i + 2], p[i + 3]});
    encoder.flush();
    encoder.data.insert(encoder.data.end(), endMarker.begin(), endMarker.end());
    return std::move(encoder.data);
}

std::optional<gfx::Image> decodeQoi(Bytes data) {
    if (!validHeader(data)) return {};
    const unsigned w = bigEndian(data.subspan(4)), h = bigEndian(data.subspan(8));
    if (!detail::validSize(w, h) || !std::ranges::equal(data.last(8), endMarker)) return {};
    Decoder decoder{data.subspan(14, data.size() - 22)};
    gfx::Image image{w, h, {}};
    image.pixels.reserve(w * h * 4);
    for (unsigned i = 0; i < w * h; ++i) {
        if (!decoder.next()) return {};
        auto c = decoder.color;
        decoder.index[hashPixel(c)] = c;
        image.pixels.insert(image.pixels.end(), {c.r, c.g, c.b, c.a});
    }
    if (decoder.run || !decoder.data.empty()) return {};
    return image;
}
} // namespace nuski::canvas
