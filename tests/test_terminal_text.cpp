// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/font.h>
#include <nuski/gfx/text_layout.h>
#include <nuski/gfx/unicode_props.h>
#include <nuski/ui/ui_context.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <source_location>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace nuski;
using namespace nuski::gfx;

namespace {

using Bytes = std::vector<uint8_t>;
using Table = std::pair<std::string_view, Bytes>;

void check(bool condition, std::source_location where = std::source_location::current()) {
    if (condition) return;
    std::cerr << where.file_name() << ':' << where.line() << " failed\n";
    std::exit(1);
}

void append(Bytes& bytes, std::span<const uint8_t> tail) {
    bytes.insert(bytes.end(), tail.begin(), tail.end());
}

void word(Bytes& bytes, int value) {
    const auto bits = static_cast<uint16_t>(value);
    bytes.push_back(uint8_t(bits >> 8));
    bytes.push_back(uint8_t(bits));
}

Bytes words(std::initializer_list<int> values) {
    Bytes result;
    for (auto value : values) word(result, value);
    return result;
}

void dword(Bytes& bytes, uint32_t value) {
    word(bytes, int(value >> 16));
    word(bytes, int(value & 0xffff));
}

void patchWord(Bytes& bytes, size_t at, uint16_t value) {
    bytes.at(at) = uint8_t(value >> 8);
    bytes.at(at + 1) = uint8_t(value);
}

void patchDword(Bytes& bytes, size_t at, uint32_t value) {
    patchWord(bytes, at, uint16_t(value >> 16));
    patchWord(bytes, at + 2, uint16_t(value));
}

Bytes sfnt(std::span<const Table> tables, uint32_t signature) {
    Bytes bytes(12 + tables.size() * 16);
    patchDword(bytes, 0, signature);
    patchWord(bytes, 4, uint16_t(tables.size()));
    for (size_t i = 0; i < tables.size(); ++i) {
        auto& [tag, data] = tables[i];
        const auto record = 12 + i * 16;
        std::copy(tag.begin(), tag.end(), bytes.begin() + record);
        patchDword(bytes, record + 8, uint32_t(bytes.size()));
        patchDword(bytes, record + 12, uint32_t(data.size()));
        append(bytes, data);
        while (bytes.size() % 4) bytes.push_back(0);
    }
    return bytes;
}

Bytes cmap12Single(char32_t cp, uint32_t glyph) {
    auto bytes = words({0, 1, 3, 10, 0, 12, 12, 0, 0, 28, 0, 0, 0, 1});
    dword(bytes, uint32_t(cp));
    dword(bytes, uint32_t(cp));
    dword(bytes, glyph);
    return bytes;
}

Bytes simpleRectangle() {
    Bytes bytes = words({1, 0, 0, 500, 500, 3, 0});
    append(bytes, Bytes{0x31, 0x21, 0x11, 0x21});
    append(bytes, words({500, -500, 500}));
    return bytes;
}

void verticalMetrics(Bytes& head, Bytes& hhea, uint16_t glyphCount) {
    patchDword(head, 12, 0x5f0f3cf5);
    patchWord(head, 18, 1000);
    patchWord(hhea, 4, 800);
    patchWord(hhea, 6, uint16_t(-200));
    patchWord(hhea, 34, glyphCount);
}

Bytes metricsFont() {
    Bytes head(54), hhea(36), os2(78), post(32);
    verticalMetrics(head, hhea, 2);
    patchWord(os2, 4, 400);
    patchWord(os2, 26, 70);
    patchWord(os2, 28, 250);
    os2[35] = 9;
    patchDword(post, 0, 0x00030000);
    patchWord(post, 8, uint16_t(-120));
    patchWord(post, 10, 50);
    patchDword(post, 12, 1);
    std::vector<Table> tables{
        {"head", head}, {"hhea", hhea}, {"maxp", words({0, 0x5000, 2})},
        {"hmtx", words({600, 0, 600, 0})}, {"cmap", cmap12Single(U'A', 1)},
        {"OS/2", os2}, {"post", post}, {"loca", words({0, 0, 0})}, {"glyf", {}},
    };
    return sfnt(tables, 0x10000);
}

Bytes cpalTable() {
    Bytes bytes = words({0, 2, 1, 2});
    dword(bytes, 14);
    word(bytes, 0);
    append(bytes, Bytes{0, 0, 255, 128, 0, 255, 0, 255});
    return bytes;
}

Bytes colrTable() {
    Bytes bytes;
    word(bytes, 0);
    word(bytes, 1);
    dword(bytes, 14);
    dword(bytes, 20);
    word(bytes, 1);
    append(bytes, words({1, 0, 1}));
    append(bytes, words({2, 0}));
    return bytes;
}

Bytes colorFont() {
    Bytes head(54), hhea(36);
    verticalMetrics(head, hhea, 3);
    auto glyph = simpleRectangle();
    std::vector<Table> tables{
        {"head", head}, {"hhea", hhea}, {"maxp", words({0, 0x5000, 3})},
        {"hmtx", words({1000, 0, 1000, 0, 500, 0})}, {"cmap", cmap12Single(0x1f600, 1)},
        {"loca", words({0, 0, 0, 12})}, {"glyf", std::move(glyph)},
        {"COLR", colrTable()}, {"CPAL", cpalTable()},
    };
    return sfnt(tables, 0x10000);
}

Image solidImage(unsigned size, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    Image image{size, size, std::vector<uint8_t>(size_t(size) * size * 4)};
    for (size_t at = 0; at < image.pixels.size(); at += 4) {
        image.pixels[at] = r;
        image.pixels[at + 1] = g;
        image.pixels[at + 2] = b;
        image.pixels[at + 3] = a;
    }
    return image;
}

Bytes sbixStrike(std::span<const uint8_t> png) {
    Bytes bytes;
    word(bytes, 16);
    word(bytes, 72);
    dword(bytes, 16);
    dword(bytes, 16);
    dword(bytes, uint32_t(16 + png.size() + 8));
    word(bytes, 1);
    word(bytes, 0);
    dword(bytes, 0x706e6720);
    append(bytes, png);
    return bytes;
}

Bytes sbixTable(std::span<const uint8_t> png) {
    auto strike = sbixStrike(png);
    Bytes bytes;
    word(bytes, 1);
    word(bytes, 0);
    dword(bytes, 1);
    dword(bytes, 12);
    append(bytes, strike);
    return bytes;
}

Bytes sbixFont() {
    const auto png = encodePng(solidImage(8, 20, 220, 40, 255));
    Bytes head(54), hhea(36);
    verticalMetrics(head, hhea, 2);
    std::vector<Table> tables{
        {"head", head}, {"hhea", hhea}, {"maxp", words({0, 0x5000, 2})},
        {"hmtx", words({1000, 0, 1000, 0})}, {"cmap", cmap12Single(0x1f600, 1)},
        {"sbix", sbixTable(png)},
    };
    return sfnt(tables, 0x10000);
}

size_t spritePrimCount(const FontFace& face, double px) {
    ui::UiContext ctx(face);
    const auto run = TextLayout::shape("\xf0\x9f\x98\x80", ctx.glyphs.fonts, px);
    DrawList list;
    Painter painter(list);
    ctx.glyphs.draw(painter, run, 0.f, 32.f, float(px), {255, 255, 255, 255});
    return size_t(std::count_if(list.prims().begin(), list.prims().end(), [](const DrawPrim& prim) {
        return prim.kind == uint8_t(PrimKind::SpriteRgba);
    }));
}

const DrawPrim* firstSpritePrim(double px, ui::UiContext& ctx, DrawList& list,
                                Color color = {255, 255, 255, 255}) {
    const auto run = TextLayout::shape("\xf0\x9f\x98\x80", ctx.glyphs.fonts, px);
    Painter painter(list);
    ctx.glyphs.draw(painter, run, 0.f, 32.f, float(px), color);
    for (const auto& prim : list.prims()) {
        if (prim.kind == uint8_t(PrimKind::SpriteRgba)) return &prim;
    }
    return nullptr;
}

void checkMetrics() {
    const auto face = FontFace::load(metricsFont());
    check(face.has_value());
    const auto& metrics = face->metrics();
    check(metrics.fixed_pitch && metrics.panose_monospace && face->isFixedPitch());
    check(metrics.underline_position == -120 && metrics.underline_thickness == 50);
    check(metrics.strikeout_position == 250 && metrics.strikeout_size == 70);
}

void checkCellWidths() {
    check(eastAsianCellWidth(U'A') == 1);
    check(eastAsianCellWidth(0x0301) == 0);
    check(eastAsianCellWidth(0x4e2d) == 2);
    check(eastAsianCellWidth(0xff21) == 2);
    check(eastAsianCellWidth(0x1f600) == 2);
    check(eastAsianCellWidth(0x200d) == 0);
}

void checkMaxPages() {
    const auto face = FontFace::load(metricsFont());
    check(face.has_value());
    ui::GlyphAtlasCache cache(*face);
    cache.setMaxPages(99);
    for (unsigned i = 0; i < 5; ++i) check(cache.atlas.allocate(1100, 1100).has_value());
    check(cache.atlas.pageCount() > 4 && cache.atlas.pageCount() <= 16);
    cache.setMaxPages(1);
    for (unsigned i = 0; i < 5; ++i) check(cache.atlas.allocate(1100, 1100).has_value());
    check(cache.atlas.pageCount() <= 4);
}

void checkColorRouting() {
    const auto face = FontFace::load(colorFont());
    check(face.has_value());
    check(face->colorLayers(1).size() == 1);
    check(face->hasColorGlyph(1) && !face->hasColorGlyph(0));
    check(spritePrimCount(*face, 16) == 1);
}

void checkColorPremultiplied() {
    const auto face = FontFace::load(colorFont());
    check(face.has_value());
    ui::UiContext ctx(*face);
    DrawList list;
    const auto* prim = firstSpritePrim(16, ctx, list);
    check(prim != nullptr);
    const int x = int((prim->p0 + prim->p2) * 0.5f * SkylineAtlas::maxSize);
    const int y = int((prim->p1 + prim->p3) * 0.5f * SkylineAtlas::maxSize);
    const auto page = ctx.sprites.atlas.pagePixels(prim->atlas_page);
    const auto row = size_t(ctx.sprites.atlas.pageSize(prim->atlas_page)) * 4;
    const auto at = size_t(y) * row + size_t(x) * 4;
    check(at + 3 < page.size());
    check(page[at] >= 126 && page[at] <= 130);
    check(page[at + 3] >= 126 && page[at + 3] <= 130);
}

void checkBitmapRouting() {
    static_assert(!std::is_copy_constructible_v<ui::GlyphAtlasCache>);
    static_assert(!std::is_copy_constructible_v<ui::TextResources>);
    const auto face = FontFace::load(sbixFont());
    check(face.has_value());
    const auto strike = face->bitmapStrike(1, 8);
    check(strike.has_value());
    check(strike->ppem == 16 && strike->image.width == 8 && strike->image.height == 8);
    check(face->hasColorGlyph(1));
    ui::UiContext ctx(*face);
    DrawList list;
    const auto* prim = firstSpritePrim(8, ctx, list);
    check(prim != nullptr && (prim->x1 - prim->x0) == 4.f && (prim->y1 - prim->y0) == 4.f);
    ui::UiContext ctxLow(*face), ctxHigh(*face);
    DrawList lowList, highList;
    const auto* low = firstSpritePrim(8.999, ctxLow, lowList);
    const auto* high = firstSpritePrim(9.001, ctxHigh, highList);
    check(low != nullptr && high != nullptr);
    check((low->x1 - low->x0) == (high->x1 - high->x0));
    DrawList fadedList, hiddenList;
    const auto* faded = firstSpritePrim(8, ctx, fadedList, {255, 255, 255, 128});
    check(faded != nullptr && Rgba8::unpack(faded->fill_rgba).a == 128);
    check(firstSpritePrim(8, ctx, hiddenList, {255, 255, 255, 0}) == nullptr);
    check(spritePrimCount(*face, 8) == 1);
}

} // namespace

int main() {
    checkMetrics();
    checkCellWidths();
    checkMaxPages();
    checkColorRouting();
    checkColorPremultiplied();
    checkBitmapRouting();
    return 0;
}
