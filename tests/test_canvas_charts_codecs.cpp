// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/vector_sink.h>
#include <nuski/gfx/painter.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/canvas/chart_view.h>
#include <nuski/canvas/codecs.h>
#include <nuski/ui/ui_context.h>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <numbers>
#include <type_traits>

using namespace nuski;
using namespace nuski::canvas;
static_assert(std::is_same_v<gfx::LineCap, canvas::LineCap>);
static_assert(std::is_same_v<gfx::LineJoin, canvas::LineJoin>);
namespace {
void check(bool ok, const char* message) {
    if (ok) return;
    std::cerr << message << '\n';
    std::abort();
}

constexpr gfx::Rgba8 white{255, 255, 255, 255};
struct Fixture {
    gfx::DrawList list;
    gfx::Painter painter{list};
    gfx::SkylineAtlas masks{gfx::AtlasFormat::R8}, sprites{gfx::AtlasFormat::RGBA8};
    gfx::SoftwareBackend sw;
    CanvasCache cache;
    void render() {
        check(sw.resize(320, 64, gfx::FramebufferFormat::RGBA8), "resize");
        sw.render(list, masks, sprites);
    }
    gfx::Rgba8 pixel(unsigned x, unsigned y) {
        auto p = sw.pixels().data() + 4 * (320 * y + x);
        return {p[0], p[1], p[2], p[3]};
    }
};

void primitives(gfx::Painter& p, gfx::AtlasRegion region) {
    gfx::RectF b{0, 0, 30, 30};
    auto r = gfx::CornerRadii::uniform(4);
    p.pushClip(b, r);
    p.fillRoundedRect(b, r, white);
    p.strokeRoundedRect(b, r, 2, white);
    p.drawRoundedRect(b, r, white, 1, white);
    p.drawCapsule({1, 2}, {3, 4}, 2, white);
    p.fillVerticalGradient(b, r, white, {});
    p.drawSprite(b, region, {128, 255, 255, 255});
    p.popClip();
}
void recording() {
    Fixture f;
    gfx::DrawList reference;
    gfx::Painter plain(reference);
    gfx::VectorRecording sink;
    f.painter.setVectorSink(&sink);
    f.painter.setSpriteAtlas(&f.sprites);
    auto region = f.sprites.allocate(1, 1).value();
    check(f.sprites.write(region, std::array<std::uint8_t, 4>{128, 0, 0, 128}), "upload");
    primitives(plain, region);
    primitives(f.painter, region);
    f.painter.popClip();
    auto a = reference.prims(), b = f.list.prims();
    check(a.size() == b.size() && !std::memcmp(a.data(), b.data(), a.size_bytes()), "unchanged draw list");
    auto& c = sink.commands;
    check(c.size() == 10 && c.front().kind == gfx::VectorCmdKind::Save &&
              c.back().kind == gfx::VectorCmdKind::Restore,
          "clip scope");
    check(c[3].stroke.width == 2 && !c[3].path.empty() && c[6].stroke.cap == LineCap::Round,
          "recorded strokes");
    check(c[7].paint.stops.size() == 2 && c[8].paint.color == white &&
              c[8].imageRgba == std::vector<std::uint8_t>{128, 0, 0, 128},
          "sprite straight alpha without double tint");
}

void painterSinkSwitch() {
    Fixture f;
    gfx::VectorRecording sinkA, sinkB;
    gfx::RectF box{0, 0, 20, 20};
    f.painter.setVectorSink(&sinkA);
    f.painter.pushClip(box);
    f.painter.fillRoundedRect(box, {}, white);
    f.painter.setVectorSink(&sinkB);
    f.painter.fillRoundedRect(box, {}, white);
    f.painter.popClip();
    check(sinkA.commands.size() == 3, "sinkA recorded push and fill");
    check(sinkB.commands.size() == 1, "sinkB has no unmatched restore");
    check(sinkB.commands[0].kind == gfx::VectorCmdKind::FillRect, "sinkB only recorded fill");

    f.painter.setVectorSink(&sinkA);
    f.painter.pushClip(box);
    f.painter.setVectorSink(&sinkB);
    sinkB.clear();
    f.painter.pushClip(box);
    f.painter.popClip();
    f.painter.popClip();
    check(sinkB.commands.size() == 3, "sinkB balanced clip only");
    check(sinkB.commands[0].kind == gfx::VectorCmdKind::Save, "sinkB save");
    check(sinkB.commands[1].kind == gfx::VectorCmdKind::ClipRect, "sinkB clip");
    check(sinkB.commands[2].kind == gfx::VectorCmdKind::Restore, "sinkB restore");

    sinkB.clear();
    f.painter.pushClip(box);
    f.painter.setVectorSink(&sinkB);
    f.painter.popClip();
    check(sinkB.commands.size() == 3 && sinkB.commands.back().kind == gfx::VectorCmdKind::Restore,
          "same sink preserves clip depth");

    sinkA.clear();
    sinkB.clear();
    f.painter.setVectorSink(&sinkA);
    f.painter.pushClip(box);
    f.painter.setVectorSink(&sinkB);
    f.painter.fillRoundedRect(box, {}, white);
    f.painter.setVectorSink(&sinkA);
    f.painter.popClip();
    check(sinkA.commands.size() == 3, "A->B->A preserves clip balance");
    check(sinkA.commands[0].kind == gfx::VectorCmdKind::Save, "A->B->A save");
    check(sinkA.commands[1].kind == gfx::VectorCmdKind::ClipRect, "A->B->A clip");
    check(sinkA.commands[2].kind == gfx::VectorCmdKind::Restore, "A->B->A restore");
    check(sinkB.commands.size() == 1, "A->B->A sinkB only recorded fill");
    check(sinkB.commands[0].kind == gfx::VectorCmdKind::FillRect, "A->B->A sinkB fill");
}

void canvasSinkSwitch() {
    Fixture f;
    gfx::VectorRecording sinkA, sinkB;
    f.painter.setVectorSink(&sinkA);
    {
        Canvas2D c(f.painter, f.masks, f.sprites, {0, 0, 320, 64});
        c.save();
        f.painter.setVectorSink(&sinkB);
        c.save();
        c.restore();
        c.restore();
    }
    check(sinkB.commands.size() == 2, "canvas sinkB has only balanced save/restore");
    check(sinkB.commands[0].kind == gfx::VectorCmdKind::Save &&
              sinkB.commands[1].kind == gfx::VectorCmdKind::Restore,
          "canvas sinkB no unmatched restore");

    sinkB.clear();
    f.painter.setVectorSink(&sinkA);
    {
        Canvas2D c(f.painter, f.masks, f.sprites, {0, 0, 320, 64});
        c.save();
        f.painter.setVectorSink(&sinkB);
    }
    check(sinkB.commands.empty(), "canvas destructor emits no unmatched restore after sink switch");
}

void winding() {
    Fixture f;
    for (int i = 0; i < 2; ++i) {
        auto serial = f.masks.pageMutationSerial(0);
        f.list.clear();
        Canvas2D c(f.painter, f.masks, f.sprites, {0, 0, 320, 64}, &f.cache);
        c.roundedRect({0, 0, 24, 24});
        c.roundedRect({4, 4, 16, 16});
        check(c.fill(white), "nonzero");
        c.translate(30, 0);
        check(c.fill(white, FillRule::EvenOdd), "even odd");
        if (i) check(serial == f.masks.pageMutationSerial(0), "cache reused");
    }
    f.render();
    check(f.pixel(10, 10) == white && f.pixel(40, 10).a == 0, "winding hole");
    for (auto p : f.list.prims()) check(p.flags & gfx::PathMask, "mask must not be text");
}
void transforms() {
    Fixture f;
    Canvas2D c(f.painter, f.masks, f.sprites, {0, 0, 320, 64});
    c.save();
    c.clipRect({0, 0, 32.5f, 40});
    c.clipRect({20, 5, 12.5f, 25});
    c.translate(40, 0);
    c.rotate(std::numbers::pi_v<float> / 2);
    c.scale(2, 1);
    c.roundedRect({0, 0, 20, 40}, 2);
    check(c.fill(white), "transformed fill");
    c.restore();
    check(c.transform().isIdentity(), "restore");
    c.beginPath();
    c.moveTo(4, 48);
    c.lineTo(60, 48);
    StrokeStyle style;
    style.width = 4;
    style.cap = LineCap::Square;
    style.dashes = {8, 8};
    style.dashOffset = 2;
    check(c.stroke(white, style), "dash");
    f.render();
    check(f.pixel(19, 12).a == 0 && f.pixel(22, 12) == white, "nested clips");
    check(f.pixel(32, 12).a == 128, "coincident edges");
    check(f.pixel(2, 48) == white && f.pixel(13, 48).a == 0 && f.pixel(16, 48) == white, "offset square caps");
}

void strokes() {
    Fixture f;
    Canvas2D c(f.painter, f.masks, f.sprites, {0, 0, 320, 64});
    c.moveTo(10, 30);
    c.lineTo(10, 10);
    c.lineTo(30, 10);
    StrokeStyle style;
    style.width = 10;
    for (auto join : {LineJoin::Miter, LineJoin::Bevel, LineJoin::Round}) {
        style.join = join;
        check(c.stroke(white, style), "stroke");
        c.translate(40, 0);
    }
    c.beginPath();
    c.moveTo(0, 30);
    c.quadTo(10, 0, 20, 20);
    c.cubicTo(30, 40, 35, 0, 45, 22);
    c.arcTo(50, 22, 5, 0, 3);
    style.cap = LineCap::Round;
    check(c.stroke(white, style), "curves");
    f.render();
    check(f.pixel(5, 5) == white && f.pixel(45, 5).a == 0 && f.pixel(85, 5).a == 0, "bevel cuts");
    check(f.pixel(46, 6).a == 0 && f.pixel(86, 6).a > 50, "round join");
}

void gradients() {
    Fixture f;
    gfx::VectorRecording sink;
    f.painter.setVectorSink(&sink);
    std::vector<GradientStop> stops = {{0, {255, 0, 0, 128}}, {1, {0, 0, 255, 128}}};
    {
        Canvas2D c(f.painter, f.masks, f.sprites, {0, 0, 320, 64});
        c.roundedRect({0, 0, 300, 16});
        check(c.fill(linearGradient({0, 0}, {16, 0}, stops, SpreadMode::Reflect)), "linear");
        c.beginPath();
        c.ellipse(32, 40, 22, 22);
        check(c.fill(radialGradient({32, 40}, 10, stops, SpreadMode::Repeat)), "radial");
    }
    check(f.list.prims().size() == 3 && sink.commands.size() == 5, "source recorded once");
    for (auto p : f.list.prims())
        check(p.x1 - p.x0 <= 256 && p.kind == unsigned(gfx::PrimKind::SpriteRgba), "bounded sprites");
    f.render();
    check(f.pixel(0, 2).r > 120 && f.pixel(16, 2).b > 120 && f.pixel(256, 2) == f.pixel(0, 2),
          "reflect across seam");
    check(f.pixel(32, 40).r > 110 && f.pixel(41, 40).b > 110 && f.pixel(42, 40).r > 110, "repeat radial");
}

void svg() {
    auto image = gfx::rasterizeSvg(R"svg(<svg width="32" height="32"><defs>
    <radialGradient id="r"><stop stop-color="white"/><stop offset="1" stop-color="black"/></radialGradient>
    <clipPath id="clip"><rect width="30" height="32"/></clipPath></defs>
    <g clip-path="url(#clip)"><path fill-rule="evenodd" d="M0 0H32V24H0Z M4 4H8V8H4Z" fill="url(#r)"/>
    <path d="M0 28H32" stroke="red" stroke-width="2" stroke-dasharray="4 4"/></g></svg>)svg",
                                   32, 32);
    check(image.has_value(), "svg parsing");
    auto p = [&](int x, int y) { return image->pixels.data() + 4 * (y * 32 + x); };
    check(p(16, 12)[0] > 220 && !p(6, 6)[3] && !p(31, 1)[3], "svg radial winding clip");
    check(p(1, 28)[0] == 255 && !p(5, 28)[3], "svg dash");
}

void svgEdgeCases() {
    auto dotted = gfx::rasterizeSvg(
        R"svg(<svg width="32" height="16"><path d="M4 8H28" stroke="white" stroke-width="4" stroke-linecap="round" stroke-dasharray="0 10"/></svg>)svg",
        32, 16);
    check(dotted.has_value(), "svg zero dash");
    auto dp = [&](int x, int y) { return dotted->pixels.data() + 4 * (y * 32 + x); };
    check(dp(4, 8)[3] > 200 && dp(9, 8)[3] == 0 && dp(14, 8)[3] > 200, "initial zero dash rendered");

    auto unclipped = gfx::rasterizeSvg(
        R"svg(<svg width="16" height="16"><rect width="16" height="16" fill="red" clip-path="url(#missing)"/></svg>)svg",
        16, 16);
    check(unclipped.has_value(), "svg missing clip");
    auto up = [&](int x, int y) { return unclipped->pixels.data() + 4 * (y * 16 + x); };
    check(up(8, 8)[0] == 255 && up(8, 8)[3] == 255, "missing clipPath ignored");

    auto emptyClip = gfx::rasterizeSvg(
        R"svg(<svg width="16" height="16"><defs><clipPath id="empty"/></defs><rect width="16" height="16" fill="red" clip-path="url(#empty)"/></svg>)svg",
        16, 16);
    check(emptyClip.has_value(), "svg empty clip");
    check(std::ranges::all_of(emptyClip->pixels, [](std::uint8_t v) { return v == 0; }),
          "empty clipPath clips content out");
}

void canvasWidget() {
    {
        Fixture f;
        gfx::VectorRecording sink;
        f.painter.setVectorSink(&sink);
        Canvas2D c(f.painter, f.masks, f.sprites, {0, 0, 320, 64});
        c.moveTo(0, 10);
        c.lineTo(40, 10);
        StrokeStyle zero;
        zero.width = 0;
        check(c.stroke(white, zero), "zero width stroke noop");
        check(sink.commands.size() == 2 && f.list.prims().empty(), "zero stroke not recorded");
    }
    auto face = gfx::FontFace::loadFile("tests/fixtures/test_sans.ttf");
    check(face.has_value(), "test font");
    ui::UiContext ctx(*face);
    ctx.scale = 2.0f;
    CanvasWidget widget([](Canvas2D& c) {
        c.roundedRect({2, 3, 10, 10});
        check(c.fill(white), "widget fill");
    });
    widget.arrange({10, 5, 40, 20});
    gfx::DrawList list;
    gfx::Painter painter(list);
    widget.paint(painter, ctx);
    check(!list.prims().empty(), "widget emitted prims");
    gfx::SoftwareBackend sw;
    check(sw.resize(120, 60, gfx::FramebufferFormat::RGBA8), "widget fb");
    sw.render(list, ctx.glyphs.atlas, ctx.sprites.atlas);
    auto px = [&](unsigned x, unsigned y) {
        auto p = sw.pixels().data() + 4 * (120 * y + x);
        return gfx::Rgba8{p[0], p[1], p[2], p[3]};
    };
    check(px(28, 20) == white && px(10, 5).a == 0 && px(22, 20).a == 0, "widget scale and offset");
}

std::shared_ptr<const std::vector<Sample>> samples() {
    std::vector<Sample> points;
    for (int i = 0; i < 100000; ++i) points.push_back({double(i), std::sin(i / 200.)});
    points[50007].y = -20;
    points[50011].y = 80;
    return std::make_shared<const std::vector<Sample>>(std::move(points));
}
void aggregation() {
    auto data = samples();
    auto summary = m4(*data, {0, 100000}, 1000);
    check(summary.size() <= 4000 && std::ranges::is_sorted(summary, {}, &Sample::x), "M4 order");
    for (unsigned i = 0; i < 1000; ++i) {
        auto group = std::span(*data).subspan(i * 100, 100);
        auto [a, b] = std::ranges::minmax_element(group, {}, &Sample::y);
        for (auto point : {group.front(), *a, *b, group.back()})
            check(std::ranges::binary_search(summary, point.x, {}, &Sample::x), "M4 exact columns");
    }
    auto reduced = lttb(*data, 500);
    check(reduced.size() == 500 && reduced.front() == data->front() && reduced.back() == data->back(),
          "LTTB endpoints");
    check(std::ranges::find(reduced, (*data)[50011]) != reduced.end(), "LTTB peak");
}
void chart() {
    auto face = gfx::FontFace::loadFile("tests/fixtures/test_sans.ttf");
    check(face.has_value(), "test font");
    ui::UiContext ctx(*face);
    ChartView chart;
    chart.arrange({0, 0, 564, 260});
    auto data = samples();
    auto small =
        std::make_shared<const std::vector<Sample>>(std::vector<Sample>{{0, 1}, {50000, 10}, {99999, 2}});
    chart.setSeries({{"Line", data},
                     {"Area", small, white, ChartType::Area},
                     {"Bars", small, white, ChartType::Bar},
                     {"Dots", small, white, ChartType::Scatter}});
    gfx::DrawList list;
    gfx::Painter painter(list);
    chart.paint(painter, ctx);
    auto count = std::ranges::count(list.prims(), std::uint8_t(gfx::PrimKind::Capsule), &gfx::DrawPrim::kind);
    check(count >= 500 && count <= 2010, "bounded capsules");
    chart.setSeries({{"Line", data}});
    chart.setDownsampling(Downsampling::LTTB);
    chart.paint(painter, ctx);
    chart.onMove({52 + 50003.f * 500 / 99999, 100}, ctx);
    check(chart.hover() && chart.hover()->index == 50003, "raw hover");
    chart.onScroll({302, 100, 0, -2}, ctx);
    auto r = chart.range();
    check(r.min > 0 && std::abs(r.max + r.min - 99999) < 0.01, "anchored zoom");
    chart.onPointer({300, 100, window::MouseButton::Left, true}, ctx);
    chart.onMove({340, 100}, ctx);
    chart.onPointer({340, 100, window::MouseButton::Left, false}, ctx);
    check(chart.range().min < r.min && !chart.states.pressed, "drag pan");
}

void checkHover(const ChartView& chart, std::size_t series, double y, const char* msg) {
    auto h = chart.hover();
    check(h && h->series == series && h->sample.y == y, msg);
}

void chartPickBeforePaint() {
    auto face = gfx::FontFace::loadFile("tests/fixtures/test_sans.ttf");
    check(face.has_value(), "test font");
    ui::UiContext ctx(*face);
    ChartView chart;
    chart.arrange({0, 0, 564, 260});
    auto low = std::make_shared<const std::vector<Sample>>(std::vector<Sample>{{0, 100}, {100, 100}});
    auto high = std::make_shared<const std::vector<Sample>>(std::vector<Sample>{{0, 200}, {100, 200}});
    chart.setSeries({{"Low", low}, {"High", high}});
    chart.onMove({53, 30}, ctx);
    checkHover(chart, 1, 200, "pick after setSeries high");
    chart.onMove({53, 230}, ctx);
    checkHover(chart, 0, 100, "pick after setSeries low");

    auto step = std::make_shared<const std::vector<Sample>>(
        std::vector<Sample>{{0, 0}, {40, 0}, {60, 1000}, {100, 1000}});
    auto flat = std::make_shared<const std::vector<Sample>>(
        std::vector<Sample>{{0, 100}, {40, 100}, {60, 100}, {100, 100}});
    chart.setSeries({{"Step", step}, {"Flat", flat}});
    gfx::DrawList list;
    gfx::Painter painter(list);
    chart.paint(painter, ctx);

    chart.zoom(2.5, 0);
    chart.onMove({53, 180}, ctx);
    checkHover(chart, 0, 0, "pick after zoom before paint");

    chart.pan(60);
    chart.onMove({53, 40}, ctx);
    checkHover(chart, 0, 1000, "pick after pan before paint");
}

using Bytes = std::vector<std::uint8_t>;
void qoi() {
    gfx::Image source{256, 1, {}};
    for (unsigned i = 0; i < 256; ++i) {
        auto v = std::uint8_t(i < 100 ? 0 : i);
        source.pixels.insert(source.pixels.end(), {v, v, v, 255});
    }
    source.pixels[5] = 44;
    source.pixels[7] = 0;
    auto bytes = encodeQoi(source);
    auto image = decodeQoi(bytes);
    check(image && image->pixels == source.pixels && bytes.size() < source.pixels.size(), "QOI round trip");
    for (unsigned i = 0; i < bytes.size(); ++i) check(!decodeQoi(std::span(bytes).first(i)), "truncated QOI");
    bytes[4] = 255;
    check(!decodeQoi(bytes), "QOI dimensions");
}

// Minimal hand-coded JPEG streams. DC category 4 has code 0. AC +1
// has code 00 and end-of-block has code 01. Each quantizer is eight.
Bytes header(bool progressive, unsigned sampling = 0) {
    Bytes b{255, 216, 255, 219, 0, 67, 0};
    b.insert(b.end(), 64, 8);
    b.insert(b.end(), {255, 196, 0, 39, 0, 1});
    b.insert(b.end(), 15, 0);
    b.insert(b.end(), {4, 16, 0, 2});
    b.insert(b.end(), 14, 0);
    b.insert(b.end(), {1, 0, 255, std::uint8_t(progressive ? 194 : 192), 0, std::uint8_t(sampling ? 17 : 11), 8,
                       0, 8, 0, std::uint8_t(sampling ? 8 : 16), std::uint8_t(sampling ? 3 : 1), 1,
                       std::uint8_t(sampling ? sampling : 17), 0});
    if (sampling) b.insert(b.end(), {2, 17, 0, 3, 17, 0});
    return b;
}
void grayScan(Bytes& b, std::uint8_t start, std::uint8_t end, std::uint8_t approx, Bytes block) {
    b.insert(b.end(), {255, 218, 0, 8, 1, 1, 0, start, end, approx});
    b.insert(b.end(), block.begin(), block.end());
    b.insert(b.end(), {255, 208});
    b.insert(b.end(), block.begin(), block.end());
}
Bytes jpeg(bool progressive) {
    auto b = header(progressive);
    b.insert(b.end(), {255, 221, 0, 4, 0, 1});
    if (progressive) {
        grayScan(b, 0, 0, 1, {0x47});
        grayScan(b, 1, 63, 1, {0x2f});
        grayScan(b, 0, 0, 0x10, {255, 0});
        grayScan(b, 1, 63, 0x10, {0x7f});
    } else
        grayScan(b, 0, 63, 0, {0x41, 0x7f});
    b.insert(b.end(), {255, 217});
    return b;
}
void jpegColor(unsigned sampling) {
    auto b = header(false, sampling);
    b.insert(b.end(), {255, 218, 0, 12, 3, 1, 0, 2, 0, 3, 0, 0, 63, 0});
    unsigned count = (sampling >> 4) * (sampling & 15) + 2;
    unsigned buffer = 0, left = 0;
    for (unsigned i = 0; i < count; ++i) {
        buffer = buffer * 128 + 33;
        left += 7;
        if (left >= 8) {
            left -= 8;
            b.push_back(std::uint8_t(buffer >> left));
        }
    }
    b.push_back(std::uint8_t(((buffer + 1) << (8 - left)) - 1));
    b.insert(b.end(), {255, 217});
    auto image = decodeJpeg(b);
    check(image && image->pixels[0] == 147 && image->pixels[1] == 128 && image->pixels[2] == 150, "YCbCr");
}
void jpegTests(bool progressive) {
    auto b = jpeg(progressive);
    auto image = decodeJpeg(b);
    check(image && image->width == 16 && image->height == 8, "JPEG frame");
    auto& p = image->pixels;
    check(p[0] == (progressive ? 149 : 137) && p[28] == (progressive ? 141 : 135) && p[32] == p[0],
          "IDCT and restart");
    for (unsigned i = 0; i < b.size(); ++i) {
        check(!decodeJpeg(std::span(b).first(i)), "truncated JPEG");
        auto copy = b;
        copy[i] ^= std::uint8_t(1u << (i % 8));
        auto result = decodeJpeg(copy);
        if (result) check(result->pixels.size() == 4 * result->width * result->height, "JPEG mutation");
    }
    auto restart = std::ranges::find(b, 208);
    *restart = 211;
    check(!decodeJpeg(b), "bad restart");
}

// Complete grayscale baseline JPEG using non-exhausting 1-bit codes (bits = {1, 0, ...}):
// DC category 0 ('0') and AC EOB ('0'), leaving all-ones code '1' reserved. Every 8x8 MCU
// is two zero bits and unused terminal bits are 1-padded per ITU-T T.81 section F.1.2.3.
Bytes minimalGrayJpeg(unsigned w, unsigned h) {
    Bytes b{255, 216, 255, 219, 0, 67, 0};
    b.insert(b.end(), 64, 8);
    b.insert(b.end(), {255, 196, 0, 38, 0, 1});
    b.insert(b.end(), 15, 0);
    b.insert(b.end(), {0, 16, 1});
    b.insert(b.end(), 15, 0);
    b.insert(b.end(), {0, 255, 192, 0, 11, 8, std::uint8_t(h >> 8), std::uint8_t(h),
                       std::uint8_t(w >> 8), std::uint8_t(w), 1, 1, 0x11, 0,
                       255, 218, 0, 8, 1, 1, 0, 0, 63, 0});
    const std::size_t mcus = std::size_t((w + 7) / 8) * ((h + 7) / 8);
    b.insert(b.end(), mcus / 4, 0);
    if (const unsigned rem = unsigned(mcus % 4)) b.push_back(std::uint8_t((1u << (8 - 2 * rem)) - 1));
    b.insert(b.end(), {255, 217});
    return b;
}

// Non-exhausting Huffman tables by default: bits = {1, 1, 0, ...} gives codes '0' and '10',
// leaving all-ones '11' reserved. DC symbols {0, 4}; AC symbols {0 (EOB), 1 (run 0, size 1)}.
Bytes customJpegHeader(unsigned w, unsigned h, std::uint8_t quant, bool color,
                       std::uint8_t dcCount0 = 1, std::uint8_t dcCount1 = 1) {
    Bytes b{255, 216, 255, 219, 0, 67, 0};
    b.insert(b.end(), 64, quant);
    const std::uint8_t dcSyms = std::uint8_t(dcCount0 + dcCount1);
    const std::uint8_t dhtLen = std::uint8_t(38 + dcSyms);
    b.insert(b.end(), {255, 196, 0, dhtLen, 0, dcCount0, dcCount1});
    b.insert(b.end(), 14, 0);
    b.insert(b.end(), {0, 4});
    if (dcSyms > 2) b.push_back(5);
    b.insert(b.end(), {16, 1, 1});
    b.insert(b.end(), 14, 0);
    b.insert(b.end(), {0, 1});
    b.insert(b.end(), {255, 192, 0, std::uint8_t(color ? 17 : 11), 8,
                       std::uint8_t(h >> 8), std::uint8_t(h),
                       std::uint8_t(w >> 8), std::uint8_t(w),
                       std::uint8_t(color ? 3 : 1), 1, std::uint8_t(color ? 0x22 : 0x11), 0});
    if (color) b.insert(b.end(), {2, 0x11, 0, 3, 0x11, 0});
    return b;
}

void jpegDimensionLimits() {
    auto small = minimalGrayJpeg(8, 8);
    check(small[small.size() - 3] == 0x3f, "JPEG partial byte 1-bit padded");
    for (auto [w, h] : std::array<std::pair<unsigned, unsigned>, 3>{{{8, 8}, {16384, 8}, {8, 16384}}}) {
        auto ok = decodeJpeg(minimalGrayJpeg(w, h));
        check(ok.has_value(), "JPEG valid dimension control");
        check(ok->width == w && ok->height == h, "JPEG valid dimension size");
        check(ok->pixels[0] == 128 && ok->pixels.back() == 255, "JPEG valid dimension pixels");
    }
    for (auto [w, h] : std::array<std::pair<unsigned, unsigned>, 5>{
             {{16385, 8}, {8, 16385}, {4097, 4097}, {0, 8}, {8, 0}}})
        check(!decodeJpeg(minimalGrayJpeg(w, h)), "JPEG dimension limits");
}

void jpegEdgeCases() {
    auto valid = customJpegHeader(8, 8, 8, false);
    valid.insert(valid.end(), {255, 218, 0, 8, 1, 1, 0, 0, 63, 0, 0xa1, 255, 217});
    auto gray = decodeJpeg(valid);
    check(gray && gray->width == 8 && gray->height == 8 && gray->pixels[0] == 136,
          "non-exhausting Huffman table");

    auto exhausted = customJpegHeader(8, 8, 8, false, 2, 0);
    exhausted.insert(exhausted.end(), {255, 218, 0, 8, 1, 1, 0, 0, 63, 0, 0xc3, 255, 217});
    check(!decodeJpeg(exhausted), "exhausted all-ones Huffman rejected");

    auto over = customJpegHeader(8, 8, 8, false, 3, 0);
    over.insert(over.end(), {255, 218, 0, 8, 1, 1, 0, 0, 63, 0, 0xc7, 255, 217});
    check(!decodeJpeg(over), "oversubscribed Huffman rejected");
}

void jpegChromaUpsampling() {
    auto chroma = customJpegHeader(16, 16, 128, true);
    chroma.insert(chroma.end(), {255, 218, 0, 12, 3, 1, 0, 2, 0, 3, 0, 0, 63, 0, 0x00, 0x15, 255, 217});
    auto up = decodeJpeg(chroma);
    check(up && up->width == 16 && up->height == 16, "4:2:0 frame");
    check(up->pixels[0] == 159 && up->pixels[16] == 149 && up->pixels[20] == 143 && up->pixels[60] == 97,
          "bilinear chroma upsampling");
}
} // namespace
int main() {
    recording();
    painterSinkSwitch();
    canvasSinkSwitch();
    winding();
    transforms();
    strokes();
    gradients();
    svg();
    svgEdgeCases();
    canvasWidget();
    aggregation();
    chart();
    chartPickBeforePaint();
    qoi();
    jpegTests(false);
    jpegTests(true);
    for (unsigned sampling : {0x11, 0x21, 0x22}) jpegColor(sampling);
    jpegDimensionLimits();
    jpegEdgeCases();
    jpegChromaUpsampling();
}
