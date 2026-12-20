// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/pdf/pdf_writer.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Byte = std::uint8_t;
using ByteVec = std::vector<Byte>;

void require(bool cond, std::string_view msg, int line) {
    if (cond) return;
    std::cerr << "FAIL [test_pdf.cpp:" << line << "]: " << msg << "\n";
    std::exit(1);
}

#define CHECK(expr) require((expr), #expr, __LINE__)

ByteVec readFileBytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    CHECK(static_cast<bool>(in));
    const auto sz = in.tellg();
    CHECK(sz > 0);
    ByteVec data(static_cast<std::size_t>(sz));
    in.seekg(0, std::ios::beg);
    CHECK(static_cast<bool>(in.read(reinterpret_cast<char*>(data.data()), sz)));
    return data;
}

std::string_view asStringView(const ByteVec& data) noexcept {
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

bool isSpaceChar(char c) noexcept {
    return c == ' ' || c == '\n' || c == '\r';
}

bool isDigitChar(char c) noexcept {
    return c >= '0' && c <= '9';
}

std::optional<std::size_t> parseDecimalAt(std::string_view sv, std::size_t pos) noexcept {
    while (pos < sv.size() && isSpaceChar(sv[pos])) ++pos;
    if (pos >= sv.size() || !isDigitChar(sv[pos])) return std::nullopt;
    std::size_t val = 0;
    while (pos < sv.size() && isDigitChar(sv[pos])) {
        val = val * 10u + static_cast<std::size_t>(sv[pos] - '0');
        ++pos;
    }
    return val;
}

std::optional<std::size_t> findKeyInt(std::string_view dict, std::string_view key) noexcept {
    const std::size_t pos = dict.find(key);
    if (pos == std::string_view::npos) return std::nullopt;
    return parseDecimalAt(dict, pos + key.size());
}

struct ParsedObject {
    std::uint32_t id{};
    std::size_t offset{};
    std::string dict;
    bool hasStream{};
    ByteVec rawStream;
    ByteVec decodedStream;

    std::string_view decodedText() const noexcept { return asStringView(decodedStream); }
};

struct ParsedPdf {
    std::size_t xrefOffset{};
    std::size_t objectCount{};
    std::string trailer;
    std::map<std::uint32_t, ParsedObject> objects;
};

void parseObjectStream(std::string_view full, std::size_t objStart, std::size_t endObjPos,
                       ParsedObject& obj) {
    const std::string_view body = full.substr(objStart, endObjPos - objStart);
    const std::size_t streamKey = body.find("\nstream\n");
    if (streamKey == std::string_view::npos) {
        obj.dict = std::string(body);
        return;
    }
    obj.hasStream = true;
    obj.dict = std::string(body.substr(0, streamKey));
    const auto lenOpt = findKeyInt(obj.dict, "/Length ");
    CHECK(lenOpt.has_value());
    const std::size_t dataStart = streamKey + 8u;
    CHECK(dataStart + *lenOpt + 10u <= body.size());
    const std::string_view raw = body.substr(dataStart, *lenOpt);
    CHECK(body.substr(dataStart + *lenOpt, 10u) == "\nendstream");
    obj.rawStream.assign(raw.begin(), raw.end());
    if (obj.dict.find("/Filter /FlateDecode") != std::string::npos) {
        auto inflated = nuski::pdf::zlibDecompress(obj.rawStream);
        CHECK(inflated.has_value());
        obj.decodedStream = std::move(*inflated);
    } else {
        obj.decodedStream = obj.rawStream;
    }
}

void parseXrefEntry(std::string_view full, std::size_t linePos, std::uint32_t objId,
                    ParsedPdf& out) {
    CHECK(linePos + 20u <= full.size());
    const std::string_view line = full.substr(linePos, 20u);
    CHECK(line.substr(10u, 10u) == " 00000 n \n");
    const auto offOpt = parseDecimalAt(line.substr(0, 10u), 0);
    CHECK(offOpt.has_value());
    const std::size_t off = *offOpt;
    CHECK(off < full.size());

    const std::string expectedPrefix = std::to_string(objId) + " 0 obj\n";
    CHECK(off + expectedPrefix.size() <= full.size());
    CHECK(full.substr(off, expectedPrefix.size()) == expectedPrefix);

    const std::size_t bodyStart = off + expectedPrefix.size();
    const std::size_t endObjPos = full.find("\nendobj\n", bodyStart);
    CHECK(endObjPos != std::string_view::npos);

    ParsedObject obj{};
    obj.id = objId;
    obj.offset = off;
    parseObjectStream(full, bodyStart, endObjPos, obj);
    out.objects.emplace(objId, std::move(obj));
}

ParsedPdf parseAndVerifyPdf(const ByteVec& pdfBytes, std::size_t expectedPages) {
    const std::string_view full = asStringView(pdfBytes);
    CHECK(full.starts_with("%PDF-1.4\n"));
    CHECK(full.ends_with("%%EOF\n"));

    const std::size_t startxrefPos = full.rfind("startxref\n");
    CHECK(startxrefPos != std::string_view::npos);
    const auto xrefOffOpt = parseDecimalAt(full, startxrefPos + 10u);
    CHECK(xrefOffOpt.has_value());

    ParsedPdf parsed{};
    parsed.xrefOffset = *xrefOffOpt;
    CHECK(parsed.xrefOffset < full.size());
    CHECK(full.substr(parsed.xrefOffset, 7u) == "xref\n0 ");

    const auto countOpt = parseDecimalAt(full, parsed.xrefOffset + 7u);
    CHECK(countOpt.has_value());
    CHECK(*countOpt >= 3u);
    parsed.objectCount = *countOpt;

    const std::size_t nlAfterCount = full.find('\n', parsed.xrefOffset + 7u);
    CHECK(nlAfterCount != std::string_view::npos);
    const std::size_t entry0Pos = nlAfterCount + 1u;
    CHECK(full.substr(entry0Pos, 20u) == "0000000000 65535 f \n");

    for (std::uint32_t id = 1u; id < parsed.objectCount; ++id) {
        parseXrefEntry(full, entry0Pos + std::size_t(id) * 20u, id, parsed);
    }

    const std::size_t trailerPos = entry0Pos + parsed.objectCount * 20u;
    CHECK(full.substr(trailerPos, 8u) == "trailer\n");
    parsed.trailer = std::string(full.substr(trailerPos, startxrefPos - trailerPos));
    CHECK(parsed.trailer.find("/Size " + std::to_string(parsed.objectCount)) != std::string::npos);
    CHECK(parsed.trailer.find("/Root 1 0 R") != std::string::npos);

    CHECK(parsed.objects.at(1).dict.find("/Type /Catalog") != std::string::npos);
    CHECK(parsed.objects.at(1).dict.find("/Pages 2 0 R") != std::string::npos);
    CHECK(parsed.objects.at(2).dict.find("/Type /Pages") != std::string::npos);
    CHECK(parsed.objects.at(2).dict.find("/Count " + std::to_string(expectedPages)) != std::string::npos);
    return parsed;
}

std::vector<std::uint32_t> collectPageObjectIds(const ParsedPdf& parsed) {
    std::vector<std::uint32_t> ids;
    for (const auto& [id, obj] : parsed.objects) {
        if (obj.dict.find("/Type /Page ") != std::string::npos) {
            ids.push_back(id);
        }
    }
    return ids;
}

const ParsedObject& pageContentObject(const ParsedPdf& parsed, std::uint32_t pageObjId) {
    const auto& pageObj = parsed.objects.at(pageObjId);
    const auto contentId = findKeyInt(pageObj.dict, "/Contents ");
    CHECK(contentId.has_value());
    return parsed.objects.at(static_cast<std::uint32_t>(*contentId));
}

// ============================================================================
// Test 1: Zero-Dependency Zlib / Deflate Round-Trip
// ============================================================================

void testZlibRoundTrip() {
    // Empty input canonical fixed-Huffman zlib bytes.
    const ByteVec emptyFixed = nuski::pdf::zlibCompress({}, true);
    const ByteVec expectedEmpty = {0x78, 0x9C, 0x03, 0x00, 0x00, 0x00, 0x00, 0x01};
    CHECK(emptyFixed == expectedEmpty);
    const auto decEmptyFixed = nuski::pdf::zlibDecompress(emptyFixed);
    CHECK(decEmptyFixed.has_value());
    CHECK(decEmptyFixed->empty());

    const ByteVec emptyStored = nuski::pdf::zlibCompress({}, false);
    const auto decEmptyStored = nuski::pdf::zlibDecompress(emptyStored);
    CHECK(decEmptyStored.has_value());
    CHECK(decEmptyStored->empty());

    // Highly repetitive payload: verify actual compression ratio.
    const std::string repPattern = "100 200 m 300 400 l 500 600 c h f\n";
    ByteVec repetitive;
    for (int i = 0; i < 250; ++i) {
        repetitive.insert(repetitive.end(), repPattern.begin(), repPattern.end());
    }
    const ByteVec compRep = nuski::pdf::zlibCompress(repetitive, true);
    CHECK(compRep.size() < repetitive.size() / 5u);
    const auto decRep = nuski::pdf::zlibDecompress(compRep);
    CHECK(decRep.has_value());
    CHECK(*decRep == repetitive);

    // Multi-stored-block (> 65535 bytes) pseudo-random payload.
    ByteVec large(72000u);
    std::uint32_t rng = 0x12345678u;
    for (Byte& b : large) {
        rng = rng * 1664525u + 1013904223u;
        b = static_cast<Byte>((rng >> 24) & 0xFFu);
    }
    const ByteVec compLargeStored = nuski::pdf::zlibCompress(large, false);
    const auto decLargeStored = nuski::pdf::zlibDecompress(compLargeStored);
    CHECK(decLargeStored.has_value());
    CHECK(*decLargeStored == large);

    const ByteVec compLargeFixed = nuski::pdf::zlibCompress(large, true);
    const auto decLargeFixed = nuski::pdf::zlibDecompress(compLargeFixed);
    CHECK(decLargeFixed.has_value());
    CHECK(*decLargeFixed == large);

    // Corrupted checksum must fail cleanly.
    ByteVec corrupted = compRep;
    corrupted.back() ^= 0xFFu;
    CHECK(!nuski::pdf::zlibDecompress(corrupted).has_value());
}

// ============================================================================
// Scene Builders for Multi-Page PDF Export Test
// ============================================================================

nuski::gfx::VectorPathData makeFivePointStar(float cx, float cy, float radius) {
    nuski::gfx::VectorPathData star;
    constexpr float kPi = 3.14159265f;
    for (int i = 0; i < 5; ++i) {
        const float angle = -kPi * 0.5f + static_cast<float>(i * 2) * (2.0f * kPi / 5.0f);
        const float x = cx + radius * std::cos(angle);
        const float y = cy + radius * std::sin(angle);
        if (i == 0) star.moveTo(x, y);
        else star.lineTo(x, y);
    }
    star.close();
    return star;
}

nuski::gfx::VectorRecording buildPage1VectorShapes() {
    using namespace nuski::gfx;
    VectorRecording rec;
    rec.width = 600.0f;
    rec.height = 400.0f;
    rec.background = {248, 250, 252, 255};

    // 1. Rounded rectangle fill.
    {
        VectorCommand cmd{};
        cmd.kind = VectorCmdKind::FillRect;
        cmd.rect = {20.0f, 20.0f, 140.0f, 80.0f};
        cmd.radii = CornerRadii::uniform(12.0f);
        cmd.paint = {PaintKind::Solid, {37, 99, 235, 255}, 0, 0, 0, 0, 0, 0, SpreadMode::Pad, {}};
        rec.onCommand(cmd);
    }
    // 2. Quadratic curve (exact degree elevation to cubic: (10,10)->(40,70)->(70,10)).
    {
        VectorCommand cmd{};
        cmd.kind = VectorCmdKind::StrokePath;
        cmd.path.moveTo(10.0f, 10.0f);
        cmd.path.quadTo(40.0f, 70.0f, 70.0f, 10.0f);
        cmd.path.cubicTo(90.0f, 20.0f, 110.0f, 80.0f, 130.0f, 40.0f);
        cmd.stroke = {3.5f, 6.0f, LineCap::Round, LineJoin::Round, {8.0f, 4.0f}, 2.0f};
        cmd.paint.kind = PaintKind::Solid;
        cmd.paint.color = {15, 23, 42, 255};
        rec.onCommand(cmd);
    }
    // 3. Even-odd star.
    {
        VectorCommand cmd{};
        cmd.kind = VectorCmdKind::FillPath;
        cmd.fillRule = FillRule::EvenOdd;
        cmd.path = makeFivePointStar(300.0f, 120.0f, 60.0f);
        cmd.paint.kind = PaintKind::Solid;
        cmd.paint.color = {234, 88, 12, 255};
        rec.onCommand(cmd);
    }
    // 4. Save + transform + ClipRect + EvenOdd ClipPath + Alpha ExtGState + Restore.
    {
        VectorCommand save{};
        save.kind = VectorCmdKind::Save;
        save.transform = Transform2D::translate(20.0f, 30.0f);
        rec.onCommand(save);

        VectorCommand clipR{};
        clipR.kind = VectorCmdKind::ClipRect;
        clipR.rect = {0.0f, 0.0f, 200.0f, 150.0f};
        rec.onCommand(clipR);

        VectorCommand clipP{};
        clipP.kind = VectorCmdKind::ClipPath;
        clipP.fillRule = FillRule::EvenOdd;
        clipP.path = makeFivePointStar(100.0f, 75.0f, 50.0f);
        rec.onCommand(clipP);

        VectorCommand alphaBox{};
        alphaBox.kind = VectorCmdKind::FillRect;
        alphaBox.rect = {10.0f, 10.0f, 120.0f, 90.0f};
        alphaBox.opacity = 0.5f;
        alphaBox.paint.kind = PaintKind::Solid;
        alphaBox.paint.color = {220, 38, 38, 255};
        rec.onCommand(alphaBox);

        VectorCommand restore{};
        restore.kind = VectorCmdKind::Restore;
        rec.onCommand(restore);
    }
    return rec;
}

nuski::gfx::VectorRecording buildPage2ShadingsAndImage(ByteVec& expectedRgb,
                                                       ByteVec& expectedAlpha) {
    using namespace nuski::gfx;
    VectorRecording rec;
    rec.width = 500.0f;
    rec.height = 350.0f;

    // 1. Multi-stop axial linear gradient (3 stops -> FunctionType 3).
    {
        VectorCommand cmd{};
        cmd.kind = VectorCmdKind::FillRect;
        cmd.rect = {20.0f, 20.0f, 200.0f, 100.0f};
        cmd.radii = CornerRadii::uniform(8.0f);
        cmd.paint.kind = PaintKind::LinearGradient;
        cmd.paint.x0 = 20.0f;
        cmd.paint.y0 = 20.0f;
        cmd.paint.x1 = 220.0f;
        cmd.paint.y1 = 120.0f;
        cmd.paint.stops = {
            {0.0f, {255, 0, 0, 255}},
            {0.5f, {0, 255, 0, 255}},
            {1.0f, {0, 0, 255, 255}},
        };
        rec.onCommand(cmd);
    }
    // 2. Radial gradient (2 stops -> FunctionType 2).
    {
        VectorCommand cmd{};
        cmd.kind = VectorCmdKind::FillRect;
        cmd.rect = {260.0f, 20.0f, 180.0f, 180.0f};
        cmd.radii = CornerRadii::uniform(90.0f);
        cmd.paint.kind = PaintKind::RadialGradient;
        cmd.paint.x0 = 350.0f;
        cmd.paint.y0 = 110.0f;
        cmd.paint.r0 = 5.0f;
        cmd.paint.x1 = 350.0f;
        cmd.paint.y1 = 110.0f;
        cmd.paint.r1 = 90.0f;
        cmd.paint.stops = {
            {0.0f, {255, 255, 0, 255}},
            {1.0f, {128, 0, 128, 255}},
        };
        rec.onCommand(cmd);
    }
    // 3. 4x4 straight RGBA8 image with alpha channel -> /SMask.
    {
        VectorCommand img{};
        img.kind = VectorCmdKind::DrawImageRgba;
        img.rect = {40.0f, 160.0f, 120.0f, 120.0f};
        img.imageWidth = 4u;
        img.imageHeight = 4u;
        expectedRgb.clear();
        expectedAlpha.clear();
        for (unsigned y = 0; y < 4u; ++y) {
            for (unsigned x = 0; x < 4u; ++x) {
                const Byte r = static_cast<Byte>(x * 64u);
                const Byte g = static_cast<Byte>(y * 64u);
                const Byte b = static_cast<Byte>((x + y) * 32u);
                const Byte a = static_cast<Byte>(64u + (y * 4u + x) * 12u);
                img.imageRgba.insert(img.imageRgba.end(), {r, g, b, a});
                expectedRgb.insert(expectedRgb.end(), {r, g, b});
                expectedAlpha.push_back(a);
            }
        }
        rec.onCommand(img);
    }
    return rec;
}

nuski::gfx::VectorRecording buildPage3FontsAndText() {
    using namespace nuski::gfx;
    VectorRecording rec;
    rec.width = 612.0f;
    rec.height = 300.0f;

    // 1. Built-in Type1 Helvetica fallback.
    {
        VectorCommand txt{};
        txt.kind = VectorCmdKind::DrawTextRun;
        txt.rect = {40.0f, 60.0f, 300.0f, 20.0f};
        txt.fontSize = 16.0f;
        txt.utf8Text = "Helvetica Fallback (PDF 1.4)";
        txt.paint.kind = PaintKind::Solid;
        txt.paint.color = {17, 24, 39, 255};
        rec.onCommand(txt);
    }
    // 2. Embedded TrueType font (UTF-8 text mode).
    {
        VectorCommand txt{};
        txt.kind = VectorCmdKind::DrawTextRun;
        txt.rect = {40.0f, 120.0f, 400.0f, 24.0f};
        txt.fontName = "TestSans";
        txt.fontSize = 20.0f;
        txt.utf8Text = "Hello Nuski PDF 1.4!";
        txt.paint.kind = PaintKind::Solid;
        txt.paint.color = {30, 64, 175, 255};
        rec.onCommand(txt);
    }
    // 3. Embedded TrueType font (explicit VectorTextGlyph mode with custom spacing).
    {
        VectorCommand txt{};
        txt.kind = VectorCmdKind::DrawTextRun;
        txt.fontName = "TestSans";
        txt.fontSize = 18.0f;
        txt.paint.kind = PaintKind::Solid;
        txt.paint.color = {22, 101, 52, 255};
        txt.glyphs = {
            {0u, U'A', 40.0f, 180.0f, 12.0f},
            {0u, U'Z', 72.0f, 180.0f, 12.0f},
        };
        rec.onCommand(txt);
    }
    return rec;
}

nuski::gfx::DrawList buildPage4DrawList() {
    using namespace nuski::gfx;
    DrawList list;
    list.pushClip({10.0f, 10.0f, 380.0f, 260.0f}, CornerRadii::uniform(10.0f));

    // RoundedRect with fill + border.
    {
        DrawPrim p{};
        p.kind = static_cast<std::uint8_t>(PrimKind::RoundedRect);
        p.x0 = 24.0f; p.y0 = 24.0f; p.x1 = 184.0f; p.y1 = 104.0f;
        p.p0 = 10.0f; p.p1 = 10.0f; p.p2 = 10.0f; p.p3 = 10.0f;
        p.fill_rgba = Rgba8{59, 130, 246, 255}.premultiply().pack();
        p.aux_rgba = Rgba8{30, 58, 138, 255}.premultiply().pack();
        p.param_8_8 = static_cast<std::uint16_t>(2 * 256);
        list.append(p);
    }
    // VerticalGradient RoundedRect.
    {
        DrawPrim p{};
        p.kind = static_cast<std::uint8_t>(PrimKind::RoundedRect);
        p.x0 = 200.0f; p.y0 = 24.0f; p.x1 = 360.0f; p.y1 = 124.0f;
        p.p0 = 8.0f; p.p1 = 8.0f; p.p2 = 8.0f; p.p3 = 8.0f;
        p.fill_rgba = Rgba8{16, 185, 129, 255}.premultiply().pack();
        p.aux_rgba = Rgba8{6, 95, 70, 255}.premultiply().pack();
        p.flags = VerticalGradient;
        list.append(p);
    }
    // Capsule segment.
    {
        DrawPrim p{};
        p.kind = static_cast<std::uint8_t>(PrimKind::Capsule);
        p.x0 = 30.0f; p.y0 = 150.0f; p.x1 = 220.0f; p.y1 = 210.0f;
        p.p0 = 40.0f; p.p1 = 160.0f; p.p2 = 210.0f; p.p3 = 200.0f;
        p.fill_rgba = Rgba8{239, 68, 68, 255}.premultiply().pack();
        p.param_8_8 = static_cast<std::uint16_t>(4 * 256);
        list.append(p);
    }
    // Zero-length capsule (circle dot).
    {
        DrawPrim p{};
        p.kind = static_cast<std::uint8_t>(PrimKind::Capsule);
        p.x0 = 270.0f; p.y0 = 170.0f; p.x1 = 290.0f; p.y1 = 190.0f;
        p.p0 = 280.0f; p.p1 = 180.0f; p.p2 = 280.0f; p.p3 = 180.0f;
        p.fill_rgba = Rgba8{168, 85, 247, 255}.premultiply().pack();
        p.param_8_8 = static_cast<std::uint16_t>(5 * 256);
        list.append(p);
    }

    list.popClip();
    return list;
}

// ============================================================================
// Verification Helpers for Each Page
// ============================================================================

void verifyPage1Content(const ParsedPdf& parsed, std::uint32_t pageId) {
    const auto& content = pageContentObject(parsed, pageId);
    const std::string_view s = content.decodedText();
    CHECK(s.find("1 0 0 -1 0 400 cm\n") != std::string_view::npos);
    CHECK(s.find("30 50 50 50 70 10 c\n") != std::string_view::npos);
    CHECK(s.find("3.5 w\n") != std::string_view::npos);
    CHECK(s.find("1 J\n") != std::string_view::npos);
    CHECK(s.find("1 j\n") != std::string_view::npos);
    CHECK(s.find("6 M\n") != std::string_view::npos);
    CHECK(s.find("[8 4] 2 d\n") != std::string_view::npos);
    CHECK(s.find("f*\n") != std::string_view::npos);
    CHECK(s.find("W n\n") != std::string_view::npos);
    CHECK(s.find("W* n\n") != std::string_view::npos);
    CHECK(s.find("1 0 0 1 20 30 cm\n") != std::string_view::npos);
    CHECK(s.find("/GS1 gs\n") != std::string_view::npos);

    bool foundExtGState = false;
    for (const auto& entry : parsed.objects) {
        const auto& obj = entry.second;
        if (obj.dict.find("/Type /ExtGState") != std::string::npos &&
            obj.dict.find("/ca 0.5") != std::string::npos &&
            obj.dict.find("/CA 0.5") != std::string::npos) {
            foundExtGState = true;
        }
    }
    CHECK(foundExtGState);
}

void verifyImageAndSmask(const ParsedPdf& parsed, const ParsedObject& obj,
                         const ByteVec& expectedRgb, const ByteVec& expectedAlpha) {
    CHECK(obj.decodedStream == expectedRgb);
    const auto smaskId = findKeyInt(obj.dict, "/SMask ");
    CHECK(smaskId.has_value());
    const auto& smask = parsed.objects.at(static_cast<std::uint32_t>(*smaskId));
    CHECK(smask.dict.find("/ColorSpace /DeviceGray") != std::string::npos);
    CHECK(smask.decodedStream == expectedAlpha);
}

bool isRgbImageObject(const ParsedObject& obj) noexcept {
    return obj.dict.find("/Subtype /Image") != std::string::npos &&
           obj.dict.find("/ColorSpace /DeviceRGB") != std::string::npos;
}

void verifyPage2ShadingsAndImage(const ParsedPdf& parsed, std::uint32_t pageId,
                                 const ByteVec& expectedRgb, const ByteVec& expectedAlpha) {
    const std::string_view s = pageContentObject(parsed, pageId).decodedText();
    CHECK(s.find("/Sh1 sh\n") != std::string_view::npos);
    CHECK(s.find("/Sh2 sh\n") != std::string_view::npos);
    CHECK(s.find("/Im1 Do\n") != std::string_view::npos);

    bool foundAxial = false;
    bool foundRadial = false;
    bool foundStitchFn = false;
    bool foundRgbImage = false;
    for (const auto& entry : parsed.objects) {
        const auto& obj = entry.second;
        if (obj.dict.find("/ShadingType 2") != std::string::npos) foundAxial = true;
        if (obj.dict.find("/ShadingType 3") != std::string::npos) foundRadial = true;
        if (obj.dict.find("/FunctionType 3") != std::string::npos) {
            CHECK(obj.dict.find("/Bounds [0.5]") != std::string::npos);
            foundStitchFn = true;
        }
        if (isRgbImageObject(obj)) {
            foundRgbImage = true;
            verifyImageAndSmask(parsed, obj, expectedRgb, expectedAlpha);
        }
    }
    CHECK(foundAxial);
    CHECK(foundRadial);
    CHECK(foundStitchFn);
    CHECK(foundRgbImage);
}

void verifyToUnicodeEntries(std::string_view cmap) {
    CHECK(cmap.find("begincodespacerange") != std::string_view::npos);
    CHECK(cmap.find("<0000> <FFFF>") != std::string_view::npos);
    CHECK(cmap.find("beginbfchar") != std::string_view::npos);
    CHECK(cmap.find("endbfchar") != std::string_view::npos);
    CHECK(cmap.find("> <0048>\n") != std::string_view::npos); // 'H'
    CHECK(cmap.find("> <0065>\n") != std::string_view::npos); // 'e'
    CHECK(cmap.find("> <004E>\n") != std::string_view::npos); // 'N'
    CHECK(cmap.find("> <0075>\n") != std::string_view::npos); // 'u'
    CHECK(cmap.find("> <0073>\n") != std::string_view::npos); // 's'
    CHECK(cmap.find("> <006B>\n") != std::string_view::npos); // 'k'
    CHECK(cmap.find("> <0069>\n") != std::string_view::npos); // 'i'
    CHECK(cmap.find("> <0041>\n") != std::string_view::npos); // 'A'
    CHECK(cmap.find("> <005A>\n") != std::string_view::npos); // 'Z'
}

void verifyPage3Fonts(const ParsedPdf& parsed, std::uint32_t pageId, const ByteVec& ttfBytes) {
    const std::string_view s = pageContentObject(parsed, pageId).decodedText();
    CHECK(s.find("/F0 16 Tf\n") != std::string_view::npos);
    CHECK(s.find("(Helvetica Fallback \\(PDF 1.4\\)) Tj\n") != std::string_view::npos);
    CHECK(s.find("/F1 20 Tf\n") != std::string_view::npos);
    CHECK(s.find("] TJ\n") != std::string_view::npos);

    bool foundHelvetica = false;
    bool foundType0 = false;
    bool foundCid = false;
    bool foundFontFile2 = false;
    for (const auto& entry : parsed.objects) {
        const auto& obj = entry.second;
        if (obj.dict.find("/BaseFont /Helvetica") != std::string::npos) foundHelvetica = true;
        if (obj.dict.find("/Subtype /Type0") != std::string::npos) {
            foundType0 = true;
            CHECK(obj.dict.find("/Encoding /Identity-H") != std::string::npos);
            const auto cmapId = findKeyInt(obj.dict, "/ToUnicode ");
            CHECK(cmapId.has_value());
            verifyToUnicodeEntries(parsed.objects.at(static_cast<std::uint32_t>(*cmapId)).decodedText());
        }
        if (obj.dict.find("/Subtype /CIDFontType2") != std::string::npos) {
            foundCid = true;
            CHECK(obj.dict.find("/CIDToGIDMap /Identity") != std::string::npos);
            CHECK(obj.dict.find("/W [") != std::string::npos);
        }
        if (obj.dict.find("/Length1 ") != std::string::npos) {
            foundFontFile2 = true;
            CHECK(obj.decodedStream == ttfBytes);
        }
    }
    CHECK(foundHelvetica);
    CHECK(foundType0);
    CHECK(foundCid);
    CHECK(foundFontFile2);
}

void verifyPage4DrawList(const ParsedPdf& parsed, std::uint32_t pageId) {
    const std::string_view s = pageContentObject(parsed, pageId).decodedText();
    CHECK(s.find("1 0 0 -1 0 280 cm\n") != std::string_view::npos);
    CHECK(s.find("W n\n") != std::string_view::npos);
    CHECK(s.find(" c\n") != std::string_view::npos);
    CHECK(s.find(" sh\n") != std::string_view::npos);
    CHECK(s.find("2 w\n") != std::string_view::npos);
    CHECK(s.find("8 w\n") != std::string_view::npos);
    CHECK(s.find("1 J\n") != std::string_view::npos);
    CHECK(s.find("S\n") != std::string_view::npos);
}

// ============================================================================
// Test 2: Full Multi-Page Export & Structural Parsing
// ============================================================================

void testMultiPageExportAndParse() {
    nuski::pdf::PdfDocument doc;
    doc.setMetadata({"Nuski Vector Report", "Nuski Test", "Vector PDF 1.4", "Nuski", "Nuski PDF"});

    std::string fontErr;
    const std::filesystem::path fontPath = NUSKI_TEST_FONT;
    const ByteVec ttfBytes = readFileBytes(fontPath);
    CHECK(doc.registerTrueTypeFontFile("TestSans", fontPath, &fontErr));

    ByteVec expectedRgb;
    ByteVec expectedAlpha;
    doc.addPage(buildPage1VectorShapes());
    doc.addPage(buildPage2ShadingsAndImage(expectedRgb, expectedAlpha));
    doc.addPage(buildPage3FontsAndText());
    doc.addDrawListPage(400.0f, 280.0f, buildPage4DrawList(), {255, 255, 255, 255});
    CHECK(doc.pageCount() == 4u);

    const ByteVec pdf = doc.finalize();
    const ByteVec pdfAgain = doc.finalize();
    CHECK(pdf == pdfAgain); // Deterministic output!

    const ParsedPdf parsed = parseAndVerifyPdf(pdf, 4u);
    const auto pageIds = collectPageObjectIds(parsed);
    CHECK(pageIds.size() == 4u);

    verifyPage1Content(parsed, pageIds[0]);
    verifyPage2ShadingsAndImage(parsed, pageIds[1], expectedRgb, expectedAlpha);
    verifyPage3Fonts(parsed, pageIds[2], ttfBytes);
    verifyPage4DrawList(parsed, pageIds[3]);
}

// ============================================================================
// Test 3: AtomicFile Write, Uncompressed Mode, and Invalid Font Rejection
// ============================================================================

void testAtomicWriteAndEdgeCases() {
    nuski::pdf::PdfWriter writer;
    writer.setCompressStreams(false);

    // Reject invalid TTF bytes cleanly.
    const ByteVec bogus = {0x00, 0x01, 0x02, 0x03, 0x04};
    CHECK(!writer.registerTrueTypeFont("BadFont", bogus));
    CHECK(!writer.registerTrueTypeFont("", bogus));

    nuski::gfx::VectorRecording rec;
    rec.width = 200.0f;
    rec.height = 100.0f;
    nuski::gfx::VectorCommand rect{};
    rect.kind = nuski::gfx::VectorCmdKind::FillRect;
    rect.rect = {10.0f, 10.0f, 80.0f, 40.0f};
    rect.paint.kind = nuski::gfx::PaintKind::Solid;
    rect.paint.color = {0, 128, 255, 255};
    rec.onCommand(rect);
    writer.addPage(rec);

    const ByteVec expected = writer.finalize();
    const ParsedPdf parsed = parseAndVerifyPdf(expected, 1u);
    const auto pageIds = collectPageObjectIds(parsed);
    CHECK(pageIds.size() == 1u);
    const auto& content = pageContentObject(parsed, pageIds[0]);
    CHECK(content.dict.find("/FlateDecode") == std::string::npos);
    CHECK(content.decodedText().find("10 10 80 40 re\n") != std::string_view::npos);

    const auto tmpPath = std::filesystem::temp_directory_path() / "nuski_test_pdf_atomic.pdf";
    std::error_code ec;
    std::filesystem::remove(tmpPath, ec);
    std::string writeErr;
    CHECK(writer.writeToFile(tmpPath, &writeErr));
    const ByteVec diskBytes = readFileBytes(tmpPath);
    CHECK(diskBytes == expected);
    std::filesystem::remove(tmpPath, ec);
}

} // namespace

int main() {
    testZlibRoundTrip();
    testMultiPageExportAndParse();
    testAtomicWriteAndEdgeCases();
    return 0;
}
