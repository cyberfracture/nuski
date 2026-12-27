// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/atlas.h>
#include <nuski/gfx/bidi.h>
#include <nuski/gfx/damage_plan.h>
#include <nuski/gfx/draw_list.h>
#include <nuski/gfx/font.h>
#include <nuski/gfx/line_break.h>
#include <nuski/gfx/ot_shaper.h>
#include <nuski/gfx/painter.h>
#include <nuski/gfx/sdf_common.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/gfx/text_layout.h>
#include <nuski/gfx/unicode_props.h>
#include <nuski/gpu/gpu_presenter.h>
#include <nuski/window/presenter.h>

#include "../src/gfx/text_wrap.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <optional>
#include <ranges>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace nuski;
using namespace nuski::gfx;
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;
using TableEntry = std::pair<std::string_view, Bytes>;

struct TestSuite {
    int failures = 0;

    void expect(bool condition, const char* message,
                std::source_location loc = std::source_location::current()) {
        if (condition) return;
        ++failures;
        std::fprintf(stderr, "[FAIL] %s:%u: %s\n", loc.file_name(), loc.line(), message);
    }
};

struct ScopedTempDir {
    fs::path path;

    explicit ScopedTempDir(std::string_view prefix) {
        static std::atomic<std::uint64_t> seq{0};
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto name = std::string(prefix) + "_" + std::to_string(tick) + "_" +
                          std::to_string(seq.fetch_add(1, std::memory_order_relaxed));
        path = fs::absolute(fs::temp_directory_path() / name);
        std::error_code ec;
        fs::create_directories(path, ec);
    }

    ~ScopedTempDir() {
        std::error_code ec;
        if (!path.empty()) fs::remove_all(path, ec);
    }

    ScopedTempDir(const ScopedTempDir&) = delete;
    ScopedTempDir& operator=(const ScopedTempDir&) = delete;
};

#if !defined(_WIN32)
struct ScopedEnvVar {
    std::string name;
    bool hadValue = false;
    std::string previous;

    ScopedEnvVar(std::string key, const std::string& value) : name(std::move(key)) {
        if (const char* cur = std::getenv(name.c_str())) {
            hadValue = true;
            previous = cur;
        }
        (void)::setenv(name.c_str(), value.c_str(), 1);
    }

    ~ScopedEnvVar() {
        if (hadValue) {
            (void)::setenv(name.c_str(), previous.c_str(), 1);
        } else {
            (void)::unsetenv(name.c_str());
        }
    }

    ScopedEnvVar(const ScopedEnvVar&) = delete;
    ScopedEnvVar& operator=(const ScopedEnvVar&) = delete;
};
#endif

Bytes loadFixtureFont(TestSuite& t) {
    std::ifstream file(NUSKI_TEST_FONT, std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    t.expect(size > 0, "fixture font must be readable and non-empty");
    if (size <= 0) return {};
    Bytes bytes(static_cast<std::size_t>(size));
    file.seekg(0);
    const bool ok = bool(file.read(reinterpret_cast<char*>(bytes.data()), size));
    t.expect(ok, "fixture font read failed");
    return ok ? bytes : Bytes{};
}

void writeBytesToFile(TestSuite& t, const fs::path& filePath, std::span<const std::uint8_t> data) {
    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
    if (!data.empty()) {
        out.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size()));
    }
    t.expect(bool(out), "failed writing temporary test file");
}

void pushU16(Bytes& b, std::uint16_t v) {
    b.push_back(static_cast<std::uint8_t>(v >> 8));
    b.push_back(static_cast<std::uint8_t>(v));
}

void pushU32(Bytes& b, std::uint32_t v) {
    pushU16(b, static_cast<std::uint16_t>(v >> 16));
    pushU16(b, static_cast<std::uint16_t>(v & 0xffffu));
}

Bytes packWords(std::initializer_list<int> values) {
    Bytes b;
    b.reserve(values.size() * 2);
    for (int v : values) pushU16(b, static_cast<std::uint16_t>(v));
    return b;
}

void patchU16(Bytes& b, std::size_t at, std::uint16_t v) {
    b.at(at) = static_cast<std::uint8_t>(v >> 8);
    b.at(at + 1) = static_cast<std::uint8_t>(v);
}

void patchU32(Bytes& b, std::size_t at, std::uint32_t v) {
    patchU16(b, at, static_cast<std::uint16_t>(v >> 16));
    patchU16(b, at + 2, static_cast<std::uint16_t>(v & 0xffffu));
}

void appendBytes(Bytes& dst, std::span<const std::uint8_t> src) {
    dst.insert(dst.end(), src.begin(), src.end());
}

void padTo4(Bytes& b) {
    while ((b.size() % 4u) != 0u) b.push_back(0);
}

std::optional<std::size_t> findSfntRecord(const Bytes& font, std::string_view tag) {
    if (font.size() < 12 || tag.size() != 4) return std::nullopt;
    const font_detail::Bytes view(font);
    const std::size_t count = view.u16(4);
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t at = 12 + i * 16;
        if (at + 16 > font.size()) break;
        if (std::equal(tag.begin(), tag.end(), font.begin() + static_cast<std::ptrdiff_t>(at))) {
            return at;
        }
    }
    return std::nullopt;
}

Bytes readSfntTable(const Bytes& font, std::string_view tag) {
    const auto rec = findSfntRecord(font, tag);
    if (!rec) return {};
    const font_detail::Bytes view(font);
    const std::size_t off = view.u32(*rec + 8);
    const std::size_t len = view.u32(*rec + 12);
    if (off > font.size() || len > font.size() - off) return {};
    return Bytes(font.begin() + static_cast<std::ptrdiff_t>(off),
                 font.begin() + static_cast<std::ptrdiff_t>(off + len));
}

Bytes replaceSfntTable(Bytes font, std::string_view tag, std::span<const std::uint8_t> payload) {
    const auto rec = findSfntRecord(font, tag);
    if (!rec) return {};
    padTo4(font);
    const auto newOff = static_cast<std::uint32_t>(font.size());
    appendBytes(font, payload);
    padTo4(font);
    patchU32(font, *rec + 8, newOff);
    patchU32(font, *rec + 12, static_cast<std::uint32_t>(payload.size()));
    return font;
}

void disableSfntTable(Bytes& font, std::string_view tag) {
    if (const auto rec = findSfntRecord(font, tag)) patchU32(font, *rec, 0);
}

// ---------------------------------------------------------------------------
// G1 — Minimized 0x0 resize must NOT permanently break presenters
// ---------------------------------------------------------------------------

DrawList makeSimpleRectList() {
    DrawList list;
    Painter painter(list);
    painter.fillRoundedRect({12.0f, 10.0f, 80.0f, 52.0f}, CornerRadii::uniform(6.0f),
                            {72, 148, 224, 255});
    return list;
}

void verifyRestoredPixels(TestSuite& t, const window::Presenter& presenter, const DrawList& list,
                          SkylineAtlas& masks, SkylineAtlas& sprites, Rgba8 clear,
                          unsigned w, unsigned h, const char* label) {
    std::vector<std::uint8_t> actual;
    std::uint32_t rw = 0;
    std::uint32_t rh = 0;
    t.expect(presenter.readbackRgba(actual, rw, rh), label);
    t.expect(rw == w && rh == h, label);
    SoftwareBackend ref;
    t.expect(ref.resize(w, h, FramebufferFormat::RGBA8), "reference resize failed");
    ref.render(list, masks, sprites, clear);
    t.expect(std::ranges::equal(actual, ref.pixels()), label);
}

void verifyMinimizedCycle(TestSuite& t, window::Presenter& presenter, const char* label) {
    constexpr unsigned w = 128;
    constexpr unsigned h = 96;
    constexpr Rgba8 clear{16, 32, 48, 255};
    SkylineAtlas masks(AtlasFormat::R8);
    SkylineAtlas sprites(AtlasFormat::RGBA8);
    const DrawList list = makeSimpleRectList();

    const auto r0 = presenter.present(list, masks, sprites, clear);
    t.expect(r0.ok, label);

    t.expect(presenter.resize(0, 0, 1.0f), "G1: resize(0, 0, 1.0f) must pause cleanly and return true");
    const auto rMin = presenter.present(list, masks, sprites, clear);
    t.expect(rMin.ok && rMin.status == window::PresentStatus::Ok,
             "G1: present() while minimized (0x0) must succeed as a clean no-op");

    t.expect(presenter.resize(w, h, 1.0f), "G1: resize(128, 96, 1.0f) after minimize must succeed");
    const auto rRestored = presenter.present(list, masks, sprites, clear);
    t.expect(rRestored.ok, "G1: present() after restoring from 0x0 must succeed");
    t.expect(!presenter.resize(12000, 8000, 2.0f),
             "G1: oversized >64Mi-px resize must fail cleanly");
    t.expect(presenter.resize(w, h, 1.0f), "G1: valid resize after oversized reject must succeed");
    const auto rRecovered = presenter.present(list, masks, sprites, clear);
    t.expect(rRecovered.ok, "G1: present() after recovering from oversized reject must succeed");
    verifyRestoredPixels(t, presenter, list, masks, sprites, clear, w, h,
                         "G1: restored frame pixels must match SoftwareBackend reference");
}

void testG1MinimizedZeroResize(TestSuite& t) {
    window::NativeSurfaceHandle handle{};
    handle.kind = window::SurfaceKind::Headless;
    handle.widthPx = 128;
    handle.heightPx = 96;
    handle.scale = 1.0f;

    auto hybrid = gpu::createPresenter(handle, window::RendererPolicy::HybridAuto);
    t.expect(bool(hybrid), "G1: createPresenter(HybridAuto) returned null");
    if (hybrid) verifyMinimizedCycle(t, *hybrid, "G1: HybridPresenter initial present failed");

    auto sw = window::createSoftwarePresenter(handle);
    t.expect(bool(sw), "G1: createSoftwarePresenter returned null");
    if (sw) verifyMinimizedCycle(t, *sw, "G1: SoftwarePresenter initial present failed");
}

// ---------------------------------------------------------------------------
// G2a — DrawList::append sanitizes NaN/Inf params & sdfClamp is NaN-safe
// ---------------------------------------------------------------------------

bool allPrimParamsFinite(const DrawPrim& p) noexcept {
    return std::isfinite(p.p0) && std::isfinite(p.p1) && std::isfinite(p.p2) &&
           std::isfinite(p.p3) && std::isfinite(p.aux0) && std::isfinite(p.aux1);
}

void testG2aDrawListAndSdfNanSanitization(TestSuite& t) {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    DrawList list;
    DrawPrim prim{};
    prim.x0 = 0.0f;
    prim.y0 = 0.0f;
    prim.x1 = 40.0f;
    prim.y1 = 40.0f;
    prim.p0 = nan;
    prim.p1 = inf;
    prim.p2 = -inf;
    prim.p3 = 4.0f;
    prim.fill_rgba = Rgba8{200, 100, 50, 255}.pack();
    prim.kind = static_cast<std::uint8_t>(PrimKind::RoundedRect);
    prim.aux0 = nan;
    prim.aux1 = inf;
    list.append(prim);

    for (const auto& stored : list.prims()) {
        t.expect(allPrimParamsFinite(stored),
                 "G2a: DrawList::append must sanitize or reject non-finite p0..p3/aux0..aux1");
    }

    const float clamped = sdf::sdfClamp(nan, 0.0f, 1.0f);
    t.expect(std::isfinite(clamped) && clamped == 0.0f,
             "G2a: sdfClamp(NaN, 0.f, 1.f) must return finite 0.f");
    const float cov = sdf::sdfCoverage(nan);
    t.expect(std::isfinite(cov) && cov == 0.0f,
             "G2a: sdfCoverage(NaN) must return finite 0.f");
}

// ---------------------------------------------------------------------------
// G2b — SkylineAtlas does NOT wastefully grow a page when alloc still won't fit
// ---------------------------------------------------------------------------

void testG2bAtlasNoWastefulGrowth(TestSuite& t) {
    SkylineAtlas atlas(AtlasFormat::R8, 2);
    const auto r0 = atlas.allocate(1022, 1020);
    t.expect(r0.has_value() && r0->page == 0, "G2b: initial 1022x1020 block must land on page 0");
    t.expect(atlas.pageSize(0) == SkylineAtlas::initialSize,
             "G2b: page 0 must start at initialSize (1024)");
    const std::uint64_t serialBefore = atlas.pageMutationSerial(0);

    // nextY on page 0 is 1024; 1500px height buckets to 1504; 1024 + 1504 = 2528 > maxSize (2048).
    const auto r1 = atlas.allocate(1000, 1500);
    t.expect(r1.has_value() && r1->page == 1, "G2b: oversized block must spill onto page 1");
    t.expect(atlas.pageSize(0) == SkylineAtlas::initialSize,
             "G2b: page 0 must stay at initialSize and NOT wastefully grow to maxSize");
    t.expect(atlas.pageMutationSerial(0) == serialBefore,
             "G2b: page 0 mutationSerial must stay unchanged when growth would still fail");

    // Positive control: page 0 SHOULD grow when the next allocation fits after growth.
    SkylineAtlas growable(AtlasFormat::R8, 2);
    const auto g0 = growable.allocate(1022, 500);
    const auto g1 = growable.allocate(1022, 1200);
    t.expect(g0.has_value() && g1.has_value() && g1->page == 0,
             "G2b: positive control allocation that fits after growth must stay on page 0");
    t.expect(growable.pageSize(0) == SkylineAtlas::maxSize,
             "G2b: positive control must grow page 0 to maxSize");
}

// ---------------------------------------------------------------------------
// G2c — DamageTracker::detectAtlasEpochReset detects atlas identity swap
// ---------------------------------------------------------------------------

std::pair<SkylineAtlas, AtlasRegion> makeSeededAtlas(TestSuite& t, AtlasFormat fmt,
                                                     std::uint8_t fill) {
    SkylineAtlas atlas(fmt, 2);
    const auto reg = atlas.allocate(16, 16);
    t.expect(reg.has_value(), "G2c: failed allocating 16x16 atlas block");
    if (!reg) return {std::move(atlas), {}};
    const std::size_t bytes = 16u * 16u * static_cast<std::size_t>(fmt);
    const std::vector<std::uint8_t> data(bytes, fill);
    t.expect(atlas.write(*reg, data), "G2c: failed writing 16x16 atlas block");
    return {std::move(atlas), *reg};
}

void testG2cDamageTrackerAtlasIdentitySwap(TestSuite& t) {
    auto [masks1, mReg1] = makeSeededAtlas(t, AtlasFormat::R8, 200);
    auto [masks2, mReg2] = makeSeededAtlas(t, AtlasFormat::R8, 200);
    auto [sprites1, sReg1] = makeSeededAtlas(t, AtlasFormat::RGBA8, 180);
    auto [sprites2, sReg2] = makeSeededAtlas(t, AtlasFormat::RGBA8, 180);
    (void)mReg2;
    (void)sReg2;
    t.expect(masks1.identity() != masks2.identity(), "G2c: mask atlases must have distinct identities");
    t.expect(sprites1.identity() != sprites2.identity(), "G2c: sprite atlases must have distinct identities");

    // Keep both prims inside tile (0, 0) of a 256x256 (16-tile) frame so dirty ratio stays 1/16.
    DrawList list;
    Painter painter(list);
    painter.drawGlyph({4.0f, 4.0f, 16.0f, 16.0f}, mReg1, {255, 255, 255, 255});
    painter.drawSprite({24.0f, 4.0f, 16.0f, 16.0f}, sReg1);

    constexpr Rgba8 clear{12, 18, 24, 255};
    DamageTracker tracker;
    const auto f1 = tracker.update(list, masks1, sprites1, clear, 256, 256);
    t.expect(f1.fullRedraw, "G2c: first frame must be fullRedraw");

    const auto unchanged = tracker.plan(list, masks1, sprites1, clear, 256, 256);
    t.expect(unchanged.unchanged(), "G2c: identical second frame must be unchanged");

    const auto swappedMask = tracker.plan(list, masks2, sprites1, clear, 256, 256);
    t.expect(swappedMask.fullRedraw,
             "G2c: swapping mask SkylineAtlas identity must trigger fullRedraw");

    const auto swappedSprite = tracker.plan(list, masks1, sprites2, clear, 256, 256);
    t.expect(swappedSprite.fullRedraw,
             "G2c: swapping sprite SkylineAtlas identity must trigger fullRedraw");
}

// ---------------------------------------------------------------------------
// G3a — FontFace::load resilience against corrupt cmap / hhea / kern
// ---------------------------------------------------------------------------

void testG3aPartialCorruptCmap(TestSuite& t, const Bytes& raw) {
    const Bytes origCmap = readSfntTable(raw, "cmap");
    t.expect(origCmap.size() >= 12, "G3a: fixture cmap missing");
    if (origCmap.size() < 12) return;

    const font_detail::Bytes view(origCmap);
    const std::uint16_t origCount = view.u16(2);
    const std::size_t headerBytes = 4u + static_cast<std::size_t>(origCount) * 8u;
    t.expect(origCmap.size() > headerBytes, "G3a: fixture cmap truncated");
    if (origCmap.size() <= headerBytes) return;

    Bytes mutated;
    pushU16(mutated, view.u16(0));
    pushU16(mutated, static_cast<std::uint16_t>(origCount + 1u));
    // Record 0: corrupt Unicode record pointing far past EOF.
    pushU16(mutated, 0);
    pushU16(mutated, 3);
    pushU32(mutated, 0x00ffffffu);
    for (std::size_t i = 0; i < origCount; ++i) {
        const std::size_t recAt = 4u + i * 8u;
        pushU16(mutated, view.u16(recAt));
        pushU16(mutated, view.u16(recAt + 2));
        pushU32(mutated, view.u32(recAt + 4) + 8u);
    }
    appendBytes(mutated, std::span<const std::uint8_t>(origCmap).subspan(headerBytes));

    const Bytes fontBytes = replaceSfntTable(raw, "cmap", mutated);
    const auto face = FontFace::load(fontBytes);
    t.expect(face.has_value(),
             "G3a: FontFace::load must survive a corrupt cmap record when a valid subtable exists");
    if (face) {
        t.expect(face->glyphId(U'A') != 0, "G3a: valid cmap subtable must still map ASCII 'A'");
    }
}

void checkNormalizedMetrics(TestSuite& t, const Bytes& raw, std::int16_t asc, std::int16_t desc,
                            const char* label) {
    Bytes hhea = readSfntTable(raw, "hhea");
    t.expect(hhea.size() >= 36, "G3a: fixture hhea missing");
    if (hhea.size() < 36) return;
    patchU16(hhea, 4, static_cast<std::uint16_t>(asc));
    patchU16(hhea, 6, static_cast<std::uint16_t>(desc));
    patchU16(hhea, 8, 0);

    const Bytes fontBytes = replaceSfntTable(raw, "hhea", hhea);
    const auto face = FontFace::load(fontBytes);
    t.expect(face.has_value(), label);
    if (!face) return;

    const auto& m = face->metrics();
    t.expect(m.ascent > m.descent, label);
    const auto wrapped = TextLayout::wrap("Ag", *face, 16.0, 200.0);
    t.expect(wrapped.lineHeight > 0.0, label);
}

void testG3aMalformedKernTable(TestSuite& t, const Bytes& raw) {
    // 1) Crafted kern claiming 65535 subtables with GPOS disabled so buildPairCache exercises kern.
    Bytes hugeKern;
    hugeKern.reserve(4u + 65535u * 6u);
    pushU16(hugeKern, 0);
    pushU16(hugeKern, 65535u);
    for (std::uint32_t i = 0; i < 65535u; ++i) {
        pushU16(hugeKern, 0);
        pushU16(hugeKern, 6);
        pushU16(hugeKern, 0);
    }
    Bytes hugeFont = replaceSfntTable(raw, "kern", hugeKern);
    disableSfntTable(hugeFont, "GPOS");

    const auto t0 = std::chrono::steady_clock::now();
    const auto hugeFace = FontFace::load(hugeFont);
    const auto hugeMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0)
                            .count();
    t.expect(hugeFace.has_value(), "G3a: crafted nTables=65535 kern must not reject valid font");
    t.expect(hugeMs < 200, "G3a: FontFace::load with nTables=65535 kern must complete in < 200 ms");

    // 2) Truncated kern claiming 65535 subtables with only 10 bytes.
    const Bytes truncKern = packWords({0, 65535, 0, 6, 1});
    Bytes truncFont = replaceSfntTable(raw, "kern", truncKern);
    disableSfntTable(truncFont, "GPOS");
    const auto t1 = std::chrono::steady_clock::now();
    const auto truncFace = FontFace::load(truncFont);
    const auto truncMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t1)
                             .count();
    t.expect(truncFace.has_value() && truncMs < 200,
             "G3a: truncated nTables=65535 kern must load cleanly in < 200 ms");
    if (truncFace) {
        (void)truncFace->kerning(truncFace->glyphId(U'A'), truncFace->glyphId(U'V'));
    }
}

void testG3aFontFaceMalformedResilience(TestSuite& t, const Bytes& raw) {
    testG3aPartialCorruptCmap(t, raw);
    checkNormalizedMetrics(t, raw, 0, 0,
                           "G3a: zeroed hhea metrics (0, 0) must normalize to ascent > descent");
    checkNormalizedMetrics(t, raw, -200, 800,
                           "G3a: inverted hhea metrics (-200, 800) must normalize to ascent > descent");
    testG3aMalformedKernTable(t, raw);
}

// ---------------------------------------------------------------------------
// G4a — TextLayout::wrap on 0, negative, and NaN must NOT snap to +infinity
// ---------------------------------------------------------------------------

void checkConstrainedWrap(TestSuite& t, const FontFace& face, std::string_view sample,
                          double maxWidth, double fullWidth, const char* label) {
    const auto layout = TextLayout::wrap(sample, face, 16.0, maxWidth);
    t.expect(std::isfinite(layout.width) && std::isfinite(layout.height),
             "G4a: wrapped dimensions must remain finite");
    const bool wrappedNarrow =
        layout.lines.empty() || (layout.lines.size() > 1 && layout.width < fullWidth * 0.5);
    t.expect(wrappedNarrow, label);
}

void testEditorBreaksMatchFullLayout(TestSuite& t, const FontFace& face) {
    const FontCollection fonts(face);
    const TextShapeParams rtl{.direction = BidiDirection::Rtl};
    for (std::string_view sample : {"", "a\r\n\nb\n", "e\xcc\x81 soft\xc2\xadhyphen  ",
                                    "one two אבג 123\xe2\x80\xa8 \n", "extraordinary"}) {
        for (double width : {0., 25., 100., std::numeric_limits<double>::infinity()}) {
            const auto starts = gfx::detail::wrappedLineStarts(sample, fonts, 14, width, rtl, 1.5);
            const auto layout = TextLayout::wrap(sample, fonts, 14, width, rtl, 1.5);
            t.expect(!starts.empty(), "even an empty editor has one row");
            t.expect(std::ranges::equal(starts, layout.lines, {}, {}, &WrappedLine::beginByte),
                     "editor and full text layout must agree on every line start");
        }
    }
}

void testG4aWrapNonPositiveAndNanWidth(TestSuite& t, const FontFace& face) {
    constexpr std::string_view sample = "hello world foo bar";
    const double fullWidth = TextLayout::measure(sample, face, 16.0).width;
    t.expect(fullWidth > 100.0, "G4a: sample text full width should exceed 100px");

    checkConstrainedWrap(t, face, sample, 0.0, fullWidth,
                         "G4a: wrap(maxWidth=0) must NOT snap to unconstrained single line");
    checkConstrainedWrap(t, face, sample, -10.0, fullWidth,
                         "G4a: wrap(maxWidth=-10) must NOT snap to unconstrained single line");
    checkConstrainedWrap(t, face, sample, std::numeric_limits<double>::quiet_NaN(), fullWidth,
                         "G4a: wrap(maxWidth=NaN) must NOT snap to unconstrained single line");

    // Positive control: +inf remains genuinely unconstrained.
    const auto infLayout =
        TextLayout::wrap(sample, face, 16.0, std::numeric_limits<double>::infinity());
    t.expect(infLayout.lines.size() == 1 && infLayout.width >= fullWidth - 1.0,
             "G4a: wrap(maxWidth=+inf) must remain unconstrained single line");
}

// ---------------------------------------------------------------------------
// G4b — Mandatory breaks (U+000B VT, U+000C FF) & BidiClass::B (0x1C..0x1E)
// ---------------------------------------------------------------------------

std::string_view lineText(std::string_view src, const WrappedLine& line) {
    return src.substr(line.beginByte, line.endByte - line.beginByte);
}

void testG4bMandatoryBreaksAndBidiClassB(TestSuite& t, const FontFace& face) {
    constexpr std::string_view vtFf = "alpha\vbeta\fgamma";
    const auto layout = TextLayout::wrap(vtFf, face, 16.0, 1000.0);
    t.expect(layout.lines.size() == 3,
             "G4b: wrap(\"alpha\\vbeta\\fgamma\", 1000) must produce 3 separate lines");
    if (layout.lines.size() == 3) {
        t.expect(lineText(vtFf, layout.lines[0]) == "alpha", "G4b: line 0 must be \"alpha\"");
        t.expect(lineText(vtFf, layout.lines[1]) == "beta", "G4b: line 1 must be \"beta\"");
        t.expect(lineText(vtFf, layout.lines[2]) == "gamma", "G4b: line 2 must be \"gamma\"");
    }

    t.expect(bidiClass(0x001c) == BidiClass::B && bidiClass(0x001d) == BidiClass::B &&
                 bidiClass(0x001e) == BidiClass::B,
             "G4b: 0x1C..0x1E must have BidiClass::B");
    constexpr std::string_view sepText = "p1\x1c" "p2\x1d" "p3\x1e" "p4";
    const auto sepLayout = TextLayout::wrap(sepText, face, 16.0, 1000.0);
    t.expect(sepLayout.lines.size() == 4,
             "G4b: BidiClass::B controls (0x1C..0x1E) must split wrapped lines");
    if (sepLayout.lines.size() == 4) {
        t.expect(lineText(sepText, sepLayout.lines[0]) == "p1", "G4b: sep line 0 must be \"p1\"");
        t.expect(lineText(sepText, sepLayout.lines[1]) == "p2", "G4b: sep line 1 must be \"p2\"");
        t.expect(lineText(sepText, sepLayout.lines[2]) == "p3", "G4b: sep line 2 must be \"p3\"");
        t.expect(lineText(sepText, sepLayout.lines[3]) == "p4", "G4b: sep line 3 must be \"p4\"");
    }
}

// ---------------------------------------------------------------------------
// G4c — UAX #9 L1 trailing whitespace before PDF & X5a-X6a isolate override
// ---------------------------------------------------------------------------

void testG4cBidiL1AndIsolateOverride(TestSuite& t) {
    // RLO (U+202E) + "ab " + PDF (U+202C) in LTR paragraph.
    constexpr std::string_view l1Sample = "\xe2\x80\xae" "ab " "\xe2\x80\xac";
    const auto l1Para = resolveBidiParagraph(l1Sample, BidiDirection::Ltr);
    const auto l1Line = reorderBidiLine(l1Para);
    t.expect(l1Line.line_levels.size() == 5, "G4c: RLO+ab +PDF must have 5 codepoints");
    if (l1Line.line_levels.size() == 5) {
        t.expect(l1Line.line_levels[1] == 1 && l1Line.line_levels[2] == 1,
                 "G4c: 'a' and 'b' inside RLO must have RTL level 1");
        t.expect(l1Line.line_levels[3] == 0,
                 "G4c: UAX #9 L1 must reset trailing WS before PDF to paragraph level 0");
    }

    // Sanity check: RLO + LRI + "a" + PDI + PDF resets override inside isolate.
    constexpr std::string_view simpleIso = "\xe2\x80\xae\xe2\x81\xa6" "a" "\xe2\x81\xa9\xe2\x80\xac";
    const auto isoPara = resolveBidiParagraph(simpleIso, BidiDirection::Ltr);
    t.expect(isoPara.chars.size() == 5 && isoPara.chars[2].level == 2,
             "G4c: 'a' inside RLO+LRI+a+PDI+PDF must resolve to LTR level 2");

    // X5b + X6a: LRI and PDI inside RLO must inherit RLO's R override status so they stay
    // level 1 even when surrounded by level-2 LRE runs (sos=L, eos=L on the level-1 sequence).
    constexpr std::string_view x5Sample =
        "\xe2\x80\xae"                 // 0: RLO (push level 1, override R)
        "\xe2\x80\xaa" "x" "\xe2\x80\xac" // 1..3: LRE 'x' PDF (level 2 -> sos=L)
        "\xe2\x81\xa6" "a" "\xe2\x81\xa9" // 4..6: LRI 'a' PDI (LRI/PDI at level 1, 'a' at level 2)
        "\xe2\x80\xaa" "y" "\xe2\x80\xac" // 7..9: LRE 'y' PDF (level 2 -> eos=L)
        "\xe2\x80\xac";                // 10: PDF
    const auto x5Para = resolveBidiParagraph(x5Sample, BidiDirection::Ltr);
    t.expect(x5Para.chars.size() == 11, "G4c: X5a-X6a sequence must have 11 codepoints");
    if (x5Para.chars.size() == 11) {
        t.expect(x5Para.chars[5].level == 2, "G4c: 'a' inside LRI isolate must be level 2");
        t.expect(x5Para.chars[4].level == 1,
                 "G4c: UAX #9 X5b must apply RLO override to LRI (level 1, not 2)");
        t.expect(x5Para.chars[6].level == 1,
                 "G4c: UAX #9 X6a must apply RLO override to PDI (level 1, not 2)");
    }
}

// ---------------------------------------------------------------------------
// G4d — ZWJ preservation in ot_shaper, VS16 in text_layout, O(N) findLineBreaks
// ---------------------------------------------------------------------------

void linkSection(Bytes& dst, std::size_t offsetField, const Bytes& section) {
    patchU16(dst, offsetField, static_cast<std::uint16_t>(dst.size()));
    appendBytes(dst, section);
}

Bytes buildSfnt(std::span<const TableEntry> tables) {
    Bytes out(12u + tables.size() * 16u, 0);
    patchU32(out, 0, 0x00010000u);
    patchU16(out, 4, static_cast<std::uint16_t>(tables.size()));
    for (std::size_t i = 0; i < tables.size(); ++i) {
        const auto& [tag, payload] = tables[i];
        const std::size_t rec = 12u + i * 16u;
        std::copy(tag.begin(), tag.end(), out.begin() + static_cast<std::ptrdiff_t>(rec));
        patchU32(out, rec + 8, static_cast<std::uint32_t>(out.size()));
        patchU32(out, rec + 12, static_cast<std::uint32_t>(payload.size()));
        appendBytes(out, payload);
        padTo4(out);
    }
    return out;
}

Bytes makeZwjVs16Cmap() {
    Bytes cmap = packWords({0, 1, 3, 10, 0, 12, 12, 0});
    pushU32(cmap, 64); // Format 12 subtable length: 16 + 4 * 12
    pushU32(cmap, 0);  // Language
    pushU32(cmap, 4);  // 4 sorted groups: 'A'->1, 'B'->2, ZWJ->5, VS16->6
    const std::pair<std::uint32_t, std::uint32_t> mappings[] = {
        {0x0041u, 1u}, {0x0042u, 2u}, {0x200du, 5u}, {0xfe0fu, 6u},
    };
    for (const auto& [cp, gid] : mappings) {
        pushU32(cmap, cp);
        pushU32(cmap, cp);
        pushU32(cmap, gid);
    }
    return cmap;
}

Bytes makeZwjVs16Gsub() {
    // GSUB Type 4 (LigatureSubstFormat1) under DFLT/ccmp:
    //   glyph 1 ('A') + glyph 5 (U+200D ZWJ) + glyph 2 ('B') -> glyph 9
    //   glyph 1 ('A') + glyph 6 (U+FE0F VS16)                -> glyph 10
    const Bytes scripts = packWords({1, 0x4446, 0x4c54, 8, 4, 0, 0, 0xffff, 1, 0});
    const Bytes features = packWords({1, 0x6363, 0x6d70, 8, 0, 1, 0});
    const Bytes ligSub = packWords({
        1, 8, 1, 14,       // substFormat=1, coverageOff=8, ligSetCount=1, ligSetOff[0]=14
        1, 1, 1,           // CoverageFormat1: covers glyph 1 ('A')
        2, 6, 14,          // LigatureSet: count=2, ligOff[0]=6, ligOff[1]=14
        9, 3, 5, 2,        // Ligature 0: ligGlyph=9, compCount=3, comps=[5 (ZWJ), 2 ('B')]
        10, 2, 6,          // Ligature 1: ligGlyph=10, compCount=2, comps=[6 (VS16)]
    });
    Bytes lookup = packWords({4, 0, 1, 8});
    appendBytes(lookup, ligSub);
    Bytes lookupList = packWords({1, 4});
    appendBytes(lookupList, lookup);

    Bytes gsub = packWords({1, 0, 0, 0, 0});
    linkSection(gsub, 4, scripts);
    linkSection(gsub, 6, features);
    linkSection(gsub, 8, lookupList);
    return gsub;
}

std::optional<FontFace> makeZwjVs16Font() {
    Bytes head(54, 0);
    patchU32(head, 12, 0x5f0f3cf5u);
    patchU16(head, 18, 1000);

    Bytes hhea(36, 0);
    patchU16(hhea, 4, 800);
    patchU16(hhea, 6, static_cast<std::uint16_t>(-200));
    patchU16(hhea, 34, 1);

    Bytes hmtx(34, 0);
    patchU16(hmtx, 0, 500);

    const std::vector<TableEntry> tables{
        {"head", head},
        {"hhea", hhea},
        {"hmtx", hmtx},
        {"maxp", packWords({1, 0, 16})},
        {"loca", Bytes(34, 0)},
        {"glyf", Bytes(4, 0)},
        {"cmap", makeZwjVs16Cmap()},
        {"GSUB", makeZwjVs16Gsub()},
    };
    return FontFace::load(buildSfnt(tables));
}

void testG4dLineBreakLinearTime(TestSuite& t) {
    std::vector<char32_t> cps(8001, 0x0301);
    cps[0] = U'a';
    const auto t0 = std::chrono::steady_clock::now();
    const auto opps = findLineBreaks(cps);
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - t0)
                               .count();
    t.expect(opps.size() == cps.size(), "G4d: findLineBreaks output size mismatch");
    if (!opps.empty()) {
        t.expect(opps[0] == LineBreakOpportunity::Prohibited,
                 "G4d: combining mark must not break after base 'a'");
        t.expect(opps.back() == LineBreakOpportunity::Mandatory,
                 "G4d: final break opportunity must be Mandatory (LB3)");
    }
    t.expect(elapsedMs < 50,
             "G4d: findLineBreaks on long combining-mark run must be O(N) (< 50 ms)");
}

void testG4dZwjAndVs16Shaping(TestSuite& t, const FontFace& sansFace) {
    const auto synth = makeZwjVs16Font();
    t.expect(synth.has_value(), "G4d: synthetic ZWJ/VS16 test font failed to load");
    if (!synth) return;

    const auto otZwj = shapeOpenType(*synth, U"A\u200dB");
    t.expect(otZwj.size() == 1 && otZwj[0].glyph_id == 9,
             "G4d: ot_shaper must preserve U+200D ZWJ during GSUB ligature matching");

    const auto layoutZwj = TextLayout::shape("A\xe2\x80\x8d" "B", *synth, 16.0);
    t.expect(layoutZwj.glyphs.size() == 1 && layoutZwj.glyphs[0].glyph_id == 9,
             "G4d: TextLayout::shape must preserve U+200D ZWJ into GSUB ligature");

    const auto layoutVs16 = TextLayout::shape("A\xef\xb8\x8f", *synth, 16.0);
    t.expect(layoutVs16.glyphs.size() == 1 && layoutVs16.glyphs[0].glyph_id == 10,
             "G4d: TextLayout::shape must NOT strip U+FE0F VS16 before OpenType shaping");

    // Unmapped VS16 in a standard text font must still avoid emitting a .notdef box.
    const auto sansVs16 = TextLayout::shape("a\xef\xb8\x8f", sansFace, 16.0);
    const bool hasNotdef =
        std::ranges::any_of(sansVs16.glyphs, [](const ShapedGlyph& g) { return g.glyph_id == 0; });
    t.expect(!hasNotdef, "G4d: unmapped VS16 must not render a .notdef glyph");
}

void testG4dZwjVs16AndLineBreakPerf(TestSuite& t, const FontFace& sansFace) {
    testG4dLineBreakLinearTime(t);
    testG4dZwjAndVs16Shaping(t, sansFace);
}

// ---------------------------------------------------------------------------
// G3b — FontCollection thread-safety & non-UTF-8 filename tolerance
// ---------------------------------------------------------------------------

void testG3bNonUtf8Discovery(TestSuite& t, const Bytes& raw) {
#if !defined(_WIN32) && !defined(__APPLE__)
    ScopedTempDir tmp("nuski_nonutf8_fonts");
    const fs::path fontsDir = tmp.path / "fonts";
    const fs::path cacheDir = tmp.path / "cache";
    std::error_code ec;
    fs::create_directories(fontsDir, ec);
    fs::create_directories(cacheDir, ec);
    t.expect(!ec, "G3b: failed creating temporary font discovery directories");

    writeBytesToFile(t, fontsDir / fs::path("\xff\xfe.ttf"), raw);
    writeBytesToFile(t, fontsDir / fs::path("nonutf8.\xff"), {});

    ScopedEnvVar dataEnv("XDG_DATA_HOME", tmp.path.string());
    ScopedEnvVar cacheEnv("XDG_CACHE_HOME", cacheDir.string());
    try {
        const auto firstPass = discoverSystemFonts();
        const auto secondPass = discoverSystemFonts();
        t.expect(!firstPass.empty() && !secondPass.empty(),
                 "G3b: discoverSystemFonts must tolerate non-UTF-8 filenames and return fonts");
    } catch (...) {
        t.expect(false, "G3b: discoverSystemFonts threw on non-UTF-8 filename");
    }
#else
    (void)t;
    (void)raw;
#endif
}

void runResolveWorker(const FontCollection& collection, const std::atomic<bool>& go,
                      std::uint32_t workerId, std::atomic<int>& okCount) {
    while (!go.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    int localOk = 0;
    for (std::uint32_t i = 0; i < 2000; ++i) {
        const char32_t missingA = static_cast<char32_t>(0x1f600u + workerId * 500u + (i % 500u));
        const char32_t missingB = static_cast<char32_t>(0x4e00u + workerId * 500u + (i % 500u));
        const char32_t uniqueMissing = static_cast<char32_t>(0xe000u + workerId * 2000u + i);
        if (collection.resolve(U'A') == 0 && collection.hasGlyph(U'A')) ++localOk;
        (void)collection.resolve(missingA);
        (void)collection.hasGlyph(missingB);
        (void)collection.resolve(uniqueMissing);
    }
    okCount.fetch_add(localOk, std::memory_order_relaxed);
}

void testG3bFontCollectionThreadSafety(TestSuite& t, const FontFace& primary, const Bytes& raw) {
    ScopedTempDir tmp("nuski_fc_threads");
    const fs::path fbPath = tmp.path / "fallback.ttf";
    writeBytesToFile(t, fbPath, raw);

    FontCollection collection(primary);
    std::vector<SystemFont> candidates;
    for (int i = 0; i < 4; ++i) {
        FontNames names{"Fallback" + std::to_string(i), "Regular", 400, false, {0, 0, 0, 0}};
        candidates.push_back(SystemFont{fbPath, 0, std::move(names)});
    }
    collection.setFallbackCandidates(std::move(candidates));

    std::atomic<bool> go{false};
    std::atomic<int> okCount{0};
    std::vector<std::thread> workers;
    workers.reserve(4);
    for (std::uint32_t id = 0; id < 4; ++id) {
        workers.emplace_back(runResolveWorker, std::cref(collection), std::cref(go), id,
                             std::ref(okCount));
    }
    go.store(true, std::memory_order_release);
    for (auto& th : workers) th.join();

    t.expect(okCount.load(std::memory_order_relaxed) == 8000,
             "G3b: concurrent FontCollection::resolve/hasGlyph must resolve ASCII deterministically");
    t.expect(collection.resolve(U'A') == 0 && collection.hasGlyph(U'A'),
             "G3b: FontCollection must remain consistent after concurrent access");
}

} // namespace

int main() {
    TestSuite t;
    const Bytes raw = loadFixtureFont(t);
    const auto face = FontFace::load(raw);
    t.expect(face.has_value(), "failed to load fixture font");
    if (!face) return 1;

    testG1MinimizedZeroResize(t);
    testG2aDrawListAndSdfNanSanitization(t);
    testG2bAtlasNoWastefulGrowth(t);
    testG2cDamageTrackerAtlasIdentitySwap(t);
    testG3aFontFaceMalformedResilience(t, raw);
    testG4aWrapNonPositiveAndNanWidth(t, *face);
    testEditorBreaksMatchFullLayout(t, *face);
    testG4bMandatoryBreaksAndBidiClassB(t, *face);
    testG4cBidiL1AndIsolateOverride(t);
    testG4dZwjVs16AndLineBreakPerf(t, *face);
    testG3bNonUtf8Discovery(t, raw);
    testG3bFontCollectionThreadSafety(t, *face, raw);

    if (t.failures > 0) {
        std::fprintf(stderr, "test_os_edge_cases_gfx: %d check(s) failed\n", t.failures);
        return 1;
    }
    std::fprintf(stdout, "test_os_edge_cases_gfx: all checks passed\n");
    return 0;
}
