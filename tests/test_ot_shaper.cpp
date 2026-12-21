// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/ot_shaper.h>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <source_location>
#include <utility>

using namespace nuski::gfx;

namespace {
using Bin = std::vector<uint8_t>;
using Tables = std::vector<std::pair<std::string_view, Bin>>;

void check(bool ok, std::source_location loc = std::source_location::current()) {
    if (ok) return;
    std::cerr << "failed at line " << loc.line() << '\n';
    std::exit(1);
}

void set(Bin& b, size_t at, size_t value) {
    check(value <= UINT16_MAX);
    b.at(at) = uint8_t(uint16_t(value) >> 8);
    b.at(at + 1) = uint8_t(value);
}

void wide(Bin& b, size_t at, size_t value) {
    check(value <= UINT32_MAX);
    set(b, at, value >> 16);
    set(b, at + 2, value & 65535);
}

void append(Bin& b, const Bin& data) { b.insert(b.end(), data.begin(), data.end()); }

Bin words(std::initializer_list<int> values) {
    Bin b;
    for (int x : values) {
        b.push_back(uint8_t(uint16_t(x) >> 8));
        b.push_back(uint8_t(x));
    }
    return b;
}

void link(Bin& b, size_t field, const Bin& data) {
    set(b, field, b.size());
    append(b, data);
}

Bin cmap() {
    Bin b = words({0,1, 3,10,0,12, 12,0, 0,0, 0,0, 0,0});
    for (auto [cp, id] : std::initializer_list<std::pair<int,int>>{
            {65,1},{0x627,2},{0x628,1},{0x64e,3},{0x710,2},{0x712,1},{0x715,3},{0x717,4},{0x7ca,1},
            {0x915,1},{0x930,2},{0x93e,5},{0x93f,3},{0x94d,4},{0xe01,1},{0xe32,2},{0xe48,3},{0xe4d,4}})
        append(b, words({0,cp,0,cp == 65 ? 90 : cp,0,id}));
    wide(b, 16, b.size() - 12);
    wide(b, 24, (b.size() - 28) / 12);
    return b;
}

Bin font(Tables tables) {
    Bin head(54), hhea(36), hmtx(66), loca(66);
    wide(head, 12, 0x5f0f3cf5);
    set(head, 18, 1000);
    set(hhea, 34, 1);
    set(hmtx, 0, 500);
    auto glyf = words({1,0,0,100,100,2,0});
    append(glyf, {0x31,0x37,0x17,50,50,100,100,0});
    for (size_t i = 2; i <= 32; ++i) set(loca, 2 * i, glyf.size() / 2);
    tables.insert(tables.end(), {{"head",head},{"hhea",hhea},{"hmtx",hmtx},{"loca",loca},
                                 {"glyf",glyf},{"maxp",words({1,0,32})},{"cmap",cmap()}});
    Bin b(12 + tables.size() * 16);
    wide(b, 0, 65536);
    set(b, 4, tables.size());
    size_t at = 12;
    for (auto& [name, bytes] : tables) {
        std::copy(name.begin(), name.end(), b.begin() + at);
        wide(b, at + 8, b.size());
        wide(b, at + 12, bytes.size());
        append(b, bytes);
        while (b.size() % 4) b.push_back(0);
        at += 16;
    }
    return b;
}

FontFace load(Tables tables) {
    auto face = FontFace::load(font(std::move(tables)));
    check(face.has_value());
    return *face;
}

Bin cover(Bin b, int id = 1, size_t field = 2) {
    link(b, field, words({1,1,id}));
    return b;
}

Bin lookup(int type, const Bin& sub, int flags = 0) {
    auto b = words({type,flags,1,0});
    if (flags & 16) append(b, words({0}));
    link(b, 6, sub);
    return b;
}

Bin layout(std::vector<Bin> lookups, std::vector<uint32_t> tags = {otTag("liga")}) {
    auto t = words({1,0,0,0,0});
    auto scripts = words({1,0x4446,0x4c54,8,4,0,0,0xffff,int(tags.size())});
    Bin features(2 + 6 * tags.size()), list(2 + 2 * lookups.size());
    set(features, 0, tags.size());
    set(list, 0, lookups.size());
    for (size_t i = 0; i < tags.size(); ++i) {
        append(scripts, words({int(i)}));
        wide(features, 2 + i * 6, tags[i]);
        link(features, 6 + i * 6, words({0,1,int(i)}));
    }
    for (size_t i = 0; i < lookups.size(); ++i) link(list, 2 + 2 * i, lookups[i]);
    link(t, 4, scripts);
    link(t, 6, features);
    link(t, 8, list);
    return t;
}

auto substitute(int type, const Bin& sub, std::u32string_view input = U"A") {
    return shapeOpenType(load({{"GSUB",layout({lookup(type,sub)})}}), input);
}

Bin ligature() { return cover(words({1,0,1,8, 1,4, 9,2,2})); }
Bin single(int delta, int id = 1) { return lookup(1, cover(words({1,0,delta}),id)); }
Bin position(int delta) { return lookup(1, cover(words({1,0,4,delta}))); }

void substitutions() {
    check(substitute(1, cover(words({1,0,2})))[0].glyph_id == 3);
    check(substitute(1, cover(words({2,0,1,5})))[0].glyph_id == 5);
    auto seq = cover(words({1,0,1,8, 2,7,8}));
    auto multi = substitute(2, seq);
    check(multi.size() == 2 && multi[0].glyph_id == 7 && multi[1].glyph_id == 8);
    check(substitute(3, seq)[0].glyph_id == 7);
    auto lig = substitute(4, ligature(), U"AB");
    check(lig.size() == 1 && lig[0].glyph_id == 9 && lig[0].components == std::vector<size_t>{0,1});
    auto ext = words({1,1,0,8});
    append(ext, cover(words({1,0,6})));
    check(substitute(7, ext)[0].glyph_id == 7);
    auto rev = cover(words({1,0,1,0,1,0,1,6}));
    rev = cover(cover(rev, 2, 6), 3, 10);
    check(substitute(8, rev, U"BAC")[1].glyph_id == 6);
    check(substitute(8, rev, U"BAD")[1].glyph_id == 1);
}

Bin context(int format, bool chain) {
    if (format == 3) {
        if (!chain) return cover(cover(words({3,2,1,0,0,0,1}),1,6),2,8);
        auto b = words({3,1,0,2,0,0,1,0,1,0,1});
        return cover(cover(cover(cover(b,3,4),1,8),2,10),4,14);
    }
    auto rule = chain ? words({1,3,2,2,1,4,1,0,1}) : words({2,1,2,0,1});
    auto set = words({1,4});
    append(set, rule);
    if (format == 1) {
        auto b = cover(words({1,0,1,0}));
        link(b, 6, set);
        return b;
    }
    auto b = cover(chain ? words({2,0,0,0,0,2,0,0}) : words({2,0,0,2,0,0}));
    auto classes = words({1,1,4,1,2,3,4});
    for (int i = 0; i < (chain ? 3 : 1); ++i) link(b, 4 + 2 * i, classes);
    link(b, chain ? 14 : 10, set);
    return b;
}

void featureSelection() {
    auto seq = cover(words({1,0,1,8, 2,7,8}));
    auto table = layout({lookup(3,seq)}, {otTag("salt")});
    // A language-specific LangSys with no default.
    auto scripts = words({1,0x6c61,0x746e,8, 0,1,0x5452,0x4b20,10, 0,0xffff,1,0});
    link(table,4,scripts);
    auto face = load({{"GSUB",table}});
    ShapingOptions options;
    options.features.push_back({otTag("salt"),2});
    check(shapeOpenType(face,U"A",options)[0].glyph_id == 1);
    options.language = otTag("TRK ");
    check(shapeOpenType(face,U"A",options)[0].glyph_id == 8);
    options.features[0].value = 0;
    check(shapeOpenType(face,U"A",options)[0].glyph_id == 1);
}

void contexts() {
    for (int f = 1; f <= 3; ++f) {
        for (int chain = 0; chain < 2; ++chain) {
            auto t = context(f, chain);
            auto sub = layout({lookup(5 + chain, t), single(9)});
            auto pos = layout({lookup(7 + chain, t), position(20)}, {otTag("kern")});
            auto face = load({{"GSUB",sub}});
            check(shapeOpenType(face,U"CABD")[1].glyph_id == 10);
            check(shapeOpenType(face,U"CACD")[1].glyph_id == 1);
            check(shapeOpenType(load({{"GPOS",pos}}),U"CABD")[1].advance == 520);
        }
    }
}

void contextEdits() {
    // Match ABC. The second record targets the deleted B, the third the surviving C.
    auto rule = words({3,3,3,0,0,0, 0,1, 1,2, 2,3});
    rule = cover(cover(cover(rule,1,6),2,8),3,10);
    auto sub = layout({lookup(5,rule),lookup(4,ligature()),single(10,3),single(4,3)});
    auto run = shapeOpenType(load({{"GSUB",sub}}),U"ABC");
    check(run.size() == 2 && run[0].glyph_id == 9 && run[1].glyph_id == 7);
    check(run[1].cluster == 2);

    set(rule,12,1);
    auto erase = lookup(2,cover(words({1,0,1,8,0}),2));
    sub = layout({lookup(5,rule),erase,single(10,3),single(4,3)});
    run = shapeOpenType(load({{"GSUB",sub}}),U"ABC");
    check(run.size() == 2 && run[0].glyph_id == 1 && run[1].glyph_id == 7);
}

void contextOffsets() {
    auto chain = cover(words({2,0,0,0,0,2,0,0}));
    link(chain,6,words({1,1,2,1,2}));
    link(chain,14,words({1,4, 1,0, 2,2, 1,0, 1,0,1}));
    auto sub = layout({lookup(6,chain),single(9)});
    auto pos = layout({lookup(8,chain),position(20)},{otTag("kern")});
    check(shapeOpenType(load({{"GSUB",sub}}),U"CABD")[1].glyph_id == 10);
    check(shapeOpenType(load({{"GPOS",pos}}),U"CABD")[1].advance == 520);

    auto bad = context(3,false);
    set(bad,8,0);
    sub = layout({lookup(5,bad),single(9)});
    check(shapeOpenType(load({{"GSUB",sub}}),U"AB")[0].glyph_id == 1);
    // A null reverse backtrack offset could otherwise read the header as coverage.
    auto reverse = cover(words({1,0,1,0,0,1,6}));
    append(reverse,words({2,2,2,2,2,2}));
    check(substitute(8,reverse,U"BA")[1].glyph_id == 1);
}

auto positioned(int type, const Bin& sub) {
    auto t = layout({lookup(type, sub)}, {otTag("kern")});
    return shapeOpenType(load({{"GPOS",t}}), U"AB");
}

void positioning() {
    check(positioned(1,cover(words({2,0,3,1,12,-8})))[0].offset_y == -8);
    check(positioned(2,cover(words({1,0,4,0,1,12, 1,2,-25})))[0].advance == 475);
    auto cls = cover(words({2,0,4,0,18,18,1,1,-20, 1,1,2,0,0}));
    check(positioned(2,cls)[0].advance == 480);
    auto cursive = words({1,14,2,0,22,28,0, 1,2,1,2, 1,430,60, 1,10,10});
    auto run = positioned(3,cursive);
    check(run[0].advance == 430 && run[1].offset_x == -10 && run[1].offset_y == 50);
    auto chain = words({1,18,3,0,28,34,28,34,0, 1,3,1,2,3, 1,430,60, 1,10,10});
    auto face = load({{"GPOS",layout({lookup(3,chain,1)}, {otTag("curs")})}});
    auto joined = shapeOpenType(face,U"ABC");
    check(joined[0].offset_y == -100 && joined[1].offset_y == -50);
    auto ext = words({1,1,0,8});
    append(ext, cover(words({1,0,4,25})));
    check(positioned(9,ext)[0].advance == 525);
}

Bin gdef() {
    auto t = words({1,2,0,0,0,0,0});
    link(t,4,words({1,1,9,1,1,3,3,0,0,0,0,2}));
    link(t,10,words({1,3,1,7}));
    link(t,12,words({1,1,0,8,1,1,3}));
    link(t,8,words({6,1,12, 1,1,9, 1,4, 1,215}));
    return t;
}

Bin attachment(int type) {
    int parent = type == 5 ? 9 : 1;
    if (type == 6) parent = 3;
    auto b = cover(cover(words({1,0,0,1,0,0}),type == 6 ? 4 : 3),parent,4);
    link(b,8,words({1,0,6,1,10,20}));
    if (type == 5) link(b,10,words({1,4,2,6,12, 1,110,220, 1,210,320}));
    else link(b,10,words({1,4,1,110,220}));
    return lookup(type,b);
}

void marks() {
    auto pos = layout({attachment(4),attachment(6)},{otTag("mark"),otTag("mkmk")});
    auto face = load({{"GDEF",gdef()},{"GPOS",pos}});
    check(face.inMarkSet(3,0) && !face.inMarkSet(4,0));
    check(face.markAttachmentClass(3) == 7);
    check(face.ligatureCarets(9) == std::vector<int32_t>{215});
    auto run = shapeOpenType(face,U"ACD");
    check(run[1].offset_x == -400 && run[1].offset_y == 200 && run[1].advance == 0);
    check(run[2].offset_y == 400);
    auto sub = layout({lookup(4,ligature(),8)});
    face = load({{"GDEF",gdef()},{"GSUB",sub},{"GPOS",layout({attachment(5)},{otTag("mark")})}});
    auto first = shapeOpenType(face,U"ACB"), last = shapeOpenType(face,U"ABC");
    check(first.size() == 2 && first[1].offset_y == 200);
    check(last.size() == 2 && last[1].offset_y == 300);
    face = load({{"GDEF",gdef()},{"GSUB",layout({lookup(4,ligature(),16)})}});
    check(shapeOpenType(face,U"ACB").size() == 3);
    check(shapeOpenType(face,U"ADB").size() == 2);
}

void rtlAttachments() {
    auto cursive = words({1,14,2,0,22,28,0, 1,2,1,2, 1,30,60, 1,460,10});
    auto pos = layout({attachment(4),lookup(3,cursive,9)},{otTag("mark"),otTag("curs")});
    auto face = load({{"GDEF",gdef()},{"GPOS",pos}});
    ShapingOptions options;
    options.right_to_left = true;
    auto run = shapeOpenType(face,U"ACB",options);
    check(run[0].advance == 470 && run[0].offset_x == -30 && run[0].offset_y == -50);
    check(run[1].advance == 0 && run[1].offset_x == 70 && run[1].offset_y == 150);
    check(run[2].advance == 460 && run[2].offset_y == 0);
}

void syriacForms() {
    auto sub = layout({single(3,2),single(4,2),single(5,2),single(6,2),single(7,2)},
                      {otTag("isol"),otTag("fina"),otTag("fin2"),otTag("fin3"),otTag("med2")});
    auto face = load({{"GSUB",sub}});
    check(shapeOpenType(face,U"\u0712\u0710\u0712")[1].glyph_id == 6);
    check(shapeOpenType(face,U"\u0717\u0710")[1].glyph_id == 7);
    check(shapeOpenType(face,U"\u0717\u0710\u0730\u0712")[1].glyph_id == 9);
    check(shapeOpenType(face,U"\u0715\u0710")[1].glyph_id == 8);
    auto pair = shapeOpenType(face,U"\u0710\u0710");
    check(pair[0].glyph_id == 5 && pair[1].glyph_id == 5);
}

void devanagariFeatures() {
    auto reph = lookup(4,cover(words({1,0,1,8, 1,4, 9,2,4}),2));
    auto half = lookup(4,cover(words({1,0,1,8, 1,4, 8,2,4}),2));
    // Presentation substitutions must run after the basic forms despite lookup order.
    auto sub = layout({single(3,9),reph,half,single(4,3)},
                      {otTag("pres"),otTag("rphf"),otTag("half"),otTag("init")});
    auto face = load({{"GSUB",sub}});
    auto run = shapeOpenType(face,U"र्का");
    check(run.size() == 3 && run[0].glyph_id == 1 && run[1].glyph_id == 5);
    check(run[2].glyph_id == 12 && run[2].components == std::vector<size_t>{0,1});
    run = shapeOpenType(face,U"र्\u200dक");
    check(run.size() == 2 && run[0].glyph_id == 8 && run[1].glyph_id == 1);
    run = shapeOpenType(face,U"किकि कि");
    check(run[0].glyph_id == 7 && run[2].glyph_id == 3 && run[5].glyph_id == 7);
}

void scriptsTest() {
    auto sub = layout({single(4),single(5),single(6),single(7)},
                      {otTag("isol"),otTag("init"),otTag("medi"),otTag("fina")});
    auto face = load({{"GSUB",sub}});
    auto run = shapeOpenType(face,U"ببَب");
    check(run[0].glyph_id == 6 && run[1].glyph_id == 7 && run[3].glyph_id == 8);
    check(shapeOpenType(face,U"ب\u200cب")[0].glyph_id == 5);
    check(shapeOpenType(face,U"ب\u200d")[0].glyph_id == 6);
    check(shapeOpenType(face,U"\u0712\u0712")[1].glyph_id == 8);
    check(shapeOpenType(face,U"\u07ca\u07ca")[1].glyph_id == 8);
    face = load({});
    run = shapeOpenType(face,U"र्कि");
    check(run.size() == 4 && run[0].glyph_id == 3 && run[1].glyph_id == 1 && run[2].glyph_id == 2);
    check(shapeOpenType(face,"कि")[0].cluster == 3);
    run = shapeOpenType(face,U"ก่ำ");
    check(run.size() == 4 && run[1].glyph_id == 4 && run[2].glyph_id == 3 && run[3].glyph_id == 2);
}

Tables layerTables(int version) {
    auto colr = words({0,1,0,14,0,20,2, 1,0,2, 2,0,3,0xffff});
    if (version == 1) {
        colr.insert(colr.begin() + 14,20,0);
        set(colr,0,1);
        wide(colr,4,34);
        wide(colr,8,40);
    }
    auto cpal = words({0,1,2,2,0,16,0,1,0x102,0x304,0x506,0x708});
    return {{"COLR",colr},{"CPAL",cpal}};
}

Bin sbixTable() {
    auto png = encodePng({1,1,{9,8,7,255}});
    auto strike = words({32,72});
    strike.resize(136);
    wide(strike,4,136);
    wide(strike,8,136);
    for (size_t i = 2; i <= 32; ++i) wide(strike,4 + 4 * i,144 + png.size());
    append(strike,words({-1,3,0x706e,0x6720}));
    append(strike,png);
    auto sbix = words({1,1,0,2,0,0,0,16});
    append(sbix,strike);
    wide(sbix,8,sbix.size());
    set(strike,0,16);
    append(sbix,strike);
    return sbix;
}

Tables cbdtTables(int index, int format) {
    auto png = encodePng({1,1,{9,8,7,255}});
    Bin cblc(56), cbdt = words({3,0});
    if (format == 17) append(cbdt,{1,1,0,2,1});
    append(cbdt,words({0,int(png.size())}));
    append(cbdt,png);
    set(cblc,0,3);
    wide(cblc,4,1);
    wide(cblc,8,56);
    wide(cblc,16,1);
    set(cblc,48,1);
    set(cblc,50,1);
    set(cblc,52,0x1010);
    append(cblc,words({1,1,0,8, index,format,0,4}));
    int bytes = int(cbdt.size()-4);
    if (index == 1) append(cblc,words({0,0,0,bytes}));
    else append(cblc,words({0,bytes,0x101,0xff03,0x100,0}));
    if (index == 5) append(cblc,words({0,1,1}));
    wide(cblc,12,cblc.size()-56);
    return {{"CBLC",cblc},{"CBDT",cbdt}};
}

void colors() {
    for (int v : {0,1}) {
        auto layers = load(layerTables(v)).colorLayers(1,1);
        check(layers.size() == 2 && layers[0].glyph_id == 2 && layers[1].palette_entry == 0xffff);
        check(layers[0].rgba == std::array<uint8_t,4>{7,6,5,8});
    }
    auto face = load({{"sbix",sbixTable()}});
    auto strike = face.bitmapStrike(1,18);
    check(strike && strike->ppem == 16 && strike->bearing_y == 4 && strike->image.pixels[0] == 9);
    check(face.bitmapStrike(1,30).value().ppem == 32);
}

void cbdtFormats() {
    auto strike = load(cbdtTables(1,17)).bitmapStrike(1,16);
    check(strike && strike->bearing_y == 2 && strike->image.pixels[2] == 7);
    check(!load(cbdtTables(1,19)).bitmapStrike(1,16));
    for (int index : {2,5}) {
        strike = load(cbdtTables(index,19)).bitmapStrike(1,16);
        check(strike && strike->bearing_x == -1 && strike->bearing_y == 3);
    }
}

Tables variable(Bin packed = {4,3,0,2,1,1,3,0,100,0,80,0x83}) {
    auto fvar = words({1,0,16,2,1,20,0,8, 0x7767,0x6874,100,0,400,0,900,0,0,256});
    auto avar = words({1,0,0,1,4,-16384,-16384,0,0,8192,4096,16384,16384});
    auto gvar = words({1,0,1,0,0,0,32,0,0,86});
    gvar.resize(86);
    auto data = words({1,10,int(packed.size()),0xa000,16384});
    append(data,packed);
    if (data.size() % 2) data.push_back(0);
    for (size_t i = 2; i <= 32; ++i) set(gvar,20 + 2 * i,data.size()/2);
    append(gvar,data);
    return {{"fvar",fvar},{"avar",avar},{"gvar",gvar}};
}

void variations() {
    auto face = load(variable());
    check(face.axes().size() == 1 && face.axes()[0].maximum == 900);
    auto key = face.instanceKey(std::array{FontVariation{otTag("wght"),650}});
    check(key.axes[0] == 4096);
    auto shape = face.outline(1,key);
    check(shape && shape->at(0).segments.at(0).to.x == 62.5);
    check(face.glyphMetrics(1,key).advance == 520);
    check(face.rasterize(1,100,key).width == 13 && face.rasterize(1,100).width == 10);
    check(load(variable()).glyphMetrics(1,key).advance == 500);
}

void variationEdges() {
    auto tables = variable();
    auto& fvar = tables[0].second;
    set(fvar,8,2);
    set(fvar,14,12);
    append(fvar,words({0x7764,0x7468,50,0,100,0,200,0,0,257}));
    auto& avar = tables[1].second;
    set(avar,6,2);
    avar.insert(avar.begin()+8,2,0);
    auto face = load(std::move(tables));
    auto key = face.instanceKey(std::array{FontVariation{otTag("wght"),650},
                                           FontVariation{otTag("wdth"),150}});
    check(key.axes == std::vector<int16_t>{8192,4096});

    // Point 3 is pp0, point 4 is pp1. Move the origin by 20 and the right edge by 80.
    face = load(variable({2,1,3,1,1,20,80,0x81}));
    auto maximum = std::array{FontVariation{otTag("wght"),900}};
    key = face.instanceKey(maximum);
    auto metrics = face.glyphMetrics(1,key);
    check(metrics.advance == 560 && metrics.left_bearing == -20);
    check(face.outline(1,key).value().at(0).start.x == -20);
    check(face.rasterize(1,100,key).bearing_x == -2);

    // More references than points. Point 0 accumulates 10 + 20, point 2 moves 50.
    face = load(variable({8,7,0,0,0,0,0,0,0,2, 7,10,20,0,0,0,0,0,50, 0x87}));
    key = face.instanceKey(maximum);
    auto shape = face.outline(1,key);
    check(shape && shape->at(0).start.x == 30);
    check(shape->at(0).segments.at(0).to.x == 90 && shape->at(0).segments.at(1).to.x == 150);
    check(face.glyphMetrics(1,key).left_bearing == 30);
}

void fuzzColorTables(const Tables& tables) {
    for (size_t i = 0; i < tables.size(); ++i) {
        for (size_t n = 0; n < tables[i].second.size(); ++n) {
            auto copy = tables;
            if (n % 2) copy[i].second.resize(n);
            else copy[i].second[n] ^= 255;
            auto face = load(std::move(copy));
            for (auto layer : face.colorLayers(1,1)) check(layer.glyph_id < face.metrics().glyph_count);
            auto strike = face.bitmapStrike(1,16);
            if (strike) check(!strike->image.pixels.empty());
        }
    }
}

void malformed() {
    auto loop = cover(words({3,1,1,0,0,0}),1,6);
    check(substitute(5,loop).size() == 1);
    auto bomb = words({1,0,1,8,100});
    bomb.resize(210);
    check(substitute(2,cover(bomb)).size() == 1);
    auto tables = variable();
    tables.emplace_back("GSUB",layout({lookup(4,ligature())}));
    tables.emplace_back("GPOS",layout({attachment(4)},{otTag("mark")}));
    tables.emplace_back("GDEF",gdef());
    for (size_t i = 0; i < tables.size(); ++i) {
        for (size_t n = 0; n < tables[i].second.size(); ++n) {
            auto copy = tables;
            if (n % 2) copy[i].second.resize(n);
            else copy[i].second[n] ^= 255;
            auto face = load(std::move(copy));
            auto key = face.instanceKey(std::array{FontVariation{otTag("wght"),900}});
            face.rasterize(1,12,key);
            face.ligatureCarets(9);
            check(shapeOpenType(face,U"ABC").size() <= 112);
        }
    }
    auto data = font(tables);
    for (size_t n = 0; n < data.size() - 4; n += 7)
        check(!FontFace::load(std::span(data).first(n)));
}
} // namespace

int main() {
    substitutions();
    featureSelection();
    contexts();
    contextEdits();
    contextOffsets();
    positioning();
    marks();
    rtlAttachments();
    syriacForms();
    devanagariFeatures();
    scriptsTest();
    colors();
    cbdtFormats();
    variations();
    variationEdges();
    fuzzColorTables(layerTables(1));
    fuzzColorTables({{"sbix",sbixTable()}});
    fuzzColorTables(cbdtTables(1,17));
    fuzzColorTables(cbdtTables(5,19));
    malformed();
}
