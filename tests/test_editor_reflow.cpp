// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/layout.h>
#include <nuski/ui/text_controls.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace nuski;
constexpr unsigned seed = 42;
constexpr float height = 900;

struct Editor {
    ui::UiContext context;
    ui::OverlayStack root;
    gfx::DrawList list;
    gfx::SoftwareBackend renderer;
    ui::TextEdit& edit;

    Editor(const gfx::FontFace& face, const std::string& text)
        : context(face), edit(root.emplace<ui::TextEdit>(text)) {
        edit.wordWrap = true;
        context.RenderFrame(root, list, 150, height);
        context.focus(&edit);
    }

    auto render(float width, float scale) {
        context.RenderFrame(root, list, width, height, scale);
        if (!renderer.resize(unsigned(width * scale), unsigned(height * scale)))
            throw std::runtime_error("Could not allocate editor framebuffer");
        renderer.render(list, context.glyphs.atlas, context.sprites.atlas);
        return renderer.pixels();
    }
};

void mutate(ui::TextEdit& edit, std::mt19937& random, int step) {
    constexpr std::array<std::string_view, 11> pieces{
        "alpha", "\n\n", "\n", " beta gamma ", "de\nlta", "א", "😀", "a\xcc\x81", "👩‍🚀", "", "العربية"};
    const int edits = step % 13 == 0 ? 3 : 1;
    for (int k = 0; k < edits; ++k) {
        const auto size = edit.text().size() + 1;
        const auto anchor = random() % size;
        edit.select(anchor, random() % 3 == 0 ? random() % size : anchor);
        edit.insert(pieces[random() % pieces.size()]);
    }
    if (step % 11 == 0) edit.undo();
    if (step % 17 == 0) edit.redo();
    using Direction = gfx::BidiDirection;
    if (step % 23 == 0)
        edit.baseDirection = edit.baseDirection == Direction::Auto ? Direction::Rtl : Direction::Auto;
}

void assertMatches(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}

ui::KeyEvent keyPress(ui::Key key, std::uint8_t mods = 0) {
    ui::KeyEvent ev{};
    ev.key = key;
    ev.mods = mods;
    ev.pressed = true;
    return ev;
}

void comparePixels(Editor& incremental, Editor& fresh, float width, float scale, const char* msg) {
    const auto actual = incremental.render(width, scale);
    const auto expected = fresh.render(width, scale);
    assertMatches(!actual.empty() && std::ranges::equal(actual, expected), msg);
}

void testMultiEditBatching(const gfx::FontFace& face) {
    std::string doc;
    for (int i = 0; i < 30; ++i) doc += "alpha beta gamma delta epsilon\n";
    Editor inc(face, doc);
    inc.render(144.f, 1.f);
    auto& e = inc.edit;
    e.select(0, 0);
    e.insert("PREFIX ");
    e.select(120, 125);
    e.insert("X\nY");
    e.select(122, 124);
    e.insert("Z");
    e.select(e.text().size() / 2, e.text().size() / 2 + 4);
    e.insert("👩‍🚀");
    e.select(e.text().size(), e.text().size());
    e.insert("TAIL");
    Editor fresh(face, e.text());
    fresh.edit.select(e.anchor(), e.cursor());
    comparePixels(inc, fresh, 144.f, 1.f, "Multi-edit batch reflow mismatch (5 edits)");

    for (int i = 0; i < 17; ++i) {
        const size_t pos = std::min(e.text().size(), size_t(i * 15));
        e.select(pos, pos);
        e.insert(i % 2 == 0 ? "q" : "\n");
    }
    e.select(0, 0);
    Editor freshFallback(face, e.text());
    freshFallback.edit.select(0, 0);
    comparePixels(inc, freshFallback, 144.f, 1.f, "Multi-edit batch fallback mismatch (17 edits)");
}

void verifyRoundTrip(Editor& ed, bool rtl) {
    const auto breaks = gfx::graphemeBreakOffsets(ed.edit.text());
    const auto fwdKey = rtl ? ui::Key::Left : ui::Key::Right;
    const auto backKey = rtl ? ui::Key::Right : ui::Key::Left;
    ed.edit.select(0, 0);
    std::vector<size_t> visited{ed.edit.cursor()};
    for (size_t step = 0; step < breaks.size() + 4 && ed.edit.cursor() < ed.edit.text().size(); ++step) {
        ed.edit.onKey(keyPress(fwdKey), ed.context);
        visited.push_back(ed.edit.cursor());
    }
    assertMatches(visited == breaks, "Forward wrapped arrow stepping mismatch");
    std::vector<size_t> backVisited{ed.edit.cursor()};
    for (size_t step = 0; step < breaks.size() + 4 && ed.edit.cursor() > 0; ++step) {
        ed.edit.onKey(keyPress(backKey), ed.context);
        backVisited.push_back(ed.edit.cursor());
    }
    std::ranges::reverse(backVisited);
    assertMatches(backVisited == breaks, "Reverse wrapped arrow stepping mismatch");
}

void testWrappedHorizontalStepping(const gfx::FontFace& face) {
    Editor ltr(face, "one two three four five six");
    ltr.render(72.f, 1.f);
    assertMatches(ltr.edit.contentHeight(ltr.context) > 60.f, "Expected LTR text to wrap");
    verifyRoundTrip(ltr, false);

    ltr.edit.select(0, 0);
    ltr.edit.onKey(keyPress(ui::Key::End), ltr.context);
    const size_t row0End = ltr.edit.cursor();
    assertMatches(row0End > 0 && row0End < ltr.edit.text().size(), "Expected soft-wrap row 0 end");
    assertMatches(ltr.edit.caretAffinity() == gfx::CaretAffinity::Upstream, "Expected upstream at End");

    ltr.edit.onKey(keyPress(ui::Key::Right), ltr.context);
    const size_t afterWrap = gfx::nextGraphemeCluster(ltr.edit.text(), row0End);
    assertMatches(ltr.edit.cursor() == afterWrap, "Expected Right to cross wrap boundary");
    assertMatches(ltr.edit.caretAffinity() == gfx::CaretAffinity::Downstream, "Expected downstream after wrap");

    ltr.edit.onKey(keyPress(ui::Key::Home), ltr.context);
    assertMatches(ltr.edit.cursor() == row0End, "Expected Home to land on row 1 start");
    assertMatches(ltr.edit.caretAffinity() == gfx::CaretAffinity::Downstream, "Expected downstream at Home");

    const size_t beforeWrap = gfx::prevGraphemeCluster(ltr.edit.text(), row0End);
    ltr.edit.onKey(keyPress(ui::Key::Left, window::ModShift), ltr.context);
    assertMatches(!ltr.edit.selectedText().empty() && ltr.edit.cursor() == beforeWrap,
                  "Expected Shift+Left to select across wrap boundary");
    ltr.edit.onKey(keyPress(ui::Key::Left), ltr.context);
    assertMatches(ltr.edit.anchor() == beforeWrap && ltr.edit.cursor() == beforeWrap,
                  "Expected Left to collapse to start across wrap");
    ltr.edit.onKey(keyPress(ui::Key::Right, window::ModShift), ltr.context);
    ltr.edit.onKey(keyPress(ui::Key::Right), ltr.context);
    assertMatches(ltr.edit.anchor() == row0End && ltr.edit.cursor() == row0End,
                  "Expected Right to collapse to end across wrap");

    Editor clusters(face, "aa\xcc\x81 bb\xcc\x81 😀 cc\xcc\x81");
    clusters.render(72.f, 1.f);
    verifyRoundTrip(clusters, false);
}

void testWrappedRtl(const gfx::FontFace& face) {
    Editor rtl(face, "אבגדהוז חטיכלמנ סעפצקרש");
    rtl.edit.baseDirection = gfx::BidiDirection::Rtl;
    rtl.render(72.f, 1.f);
    assertMatches(rtl.edit.contentHeight(rtl.context) > 40.f, "Expected RTL text to wrap");
    verifyRoundTrip(rtl, true);

    rtl.edit.select(0, rtl.edit.text().size());
    rtl.edit.onKey(keyPress(ui::Key::Left), rtl.context);
    assertMatches(rtl.edit.cursor() == rtl.edit.text().size() &&
                  rtl.edit.caretAffinity() == gfx::CaretAffinity::Upstream,
                  "Left must collapse a multi-row RTL selection to its end");
    rtl.edit.select(rtl.edit.text().size(), 0);
    rtl.edit.onKey(keyPress(ui::Key::Right), rtl.context);
    assertMatches(rtl.edit.cursor() == 0 && rtl.edit.caretAffinity() == gfx::CaretAffinity::Downstream,
                  "Right must collapse a multi-row RTL selection to its start");

    rtl.edit.select(0, 2);
    rtl.edit.onKey(keyPress(ui::Key::Left), rtl.context);
    assertMatches(rtl.edit.cursor() == 2 && rtl.edit.anchor() == 2,
                  "Expected Left to collapse RTL selection to visual left");
    rtl.edit.select(0, 2);
    rtl.edit.onKey(keyPress(ui::Key::Right), rtl.context);
    assertMatches(rtl.edit.cursor() == 0 && rtl.edit.anchor() == 0,
                  "Expected Right to collapse RTL selection to visual right");
}
void testMixedWrap(const gfx::FontFace& face) {
    const std::string prefix = "alpha ";
    Editor mixed(face, prefix + "אבג");
    auto& edit = mixed.edit;
    edit.baseDirection = gfx::BidiDirection::Ltr;
    const float width = float(gfx::TextLayout::shape(prefix, face, 14).width()) + 18.f;
    mixed.context.RenderFrame(mixed.root, mixed.list, width, height);
    edit.select(0, 0);
    edit.onKey(keyPress(ui::Key::End), mixed.context);
    assertMatches(edit.cursor() == prefix.size(), "Expected a wrap before the RTL run");
    edit.onKey(keyPress(ui::Key::Right), mixed.context);
    assertMatches(edit.cursor() == edit.text().size() &&
                  edit.caretAffinity() == gfx::CaretAffinity::Upstream,
                  "Right must enter the RTL run at its left edge");
    edit.onKey(keyPress(ui::Key::Right, window::ModShift), mixed.context);
    assertMatches(edit.selectedText() == "ג", "Shift+Right must follow RTL visual order");
    edit.onKey(keyPress(ui::Key::Left), mixed.context);
    assertMatches(edit.cursor() == edit.text().size(), "Left must collapse to the visual edge");
    edit.onKey(keyPress(ui::Key::Left), mixed.context);
    assertMatches(edit.cursor() == prefix.size() && edit.caretAffinity() == gfx::CaretAffinity::Upstream,
                  "Left must return to the preceding wrapped row");
}
} // namespace

int main() {
    const auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    if (!face) throw std::runtime_error("Missing test font");
    testMixedWrap(*face);
    std::mt19937 random(seed);
    Editor incremental(*face, "start\nmiddle\nlast\n");
    auto& edit = incremental.edit;
    for (int step = 0; step < 500; ++step) {
        mutate(edit, random, step);
        const float width = 144.f + float((step / 10) % 3) * 40.f;
        const float scale = 1.f + 0.25f * float((step / 19) % 3);
        // A new context and widget must produce exactly the same pixels as
        // the cached editor, independent of the platform's font rasterizer.
        Editor fresh(*face, edit.text());
        fresh.edit.baseDirection = edit.baseDirection;
        fresh.edit.select(edit.anchor(), edit.cursor());
        const auto actual = incremental.render(width, scale);
        const auto expected = fresh.render(width, scale);
        if (actual.empty() || !std::ranges::equal(actual, expected)) {
            std::cerr << "Editor reflow mismatch at seed " << seed << ", step " << step
                      << ", width " << width << ", scale " << scale << ", selection "
                      << edit.anchor() << ".." << edit.cursor() << '\n';
            return 1;
        }
    }
    testMultiEditBatching(*face);
    testWrappedHorizontalStepping(*face);
    testWrappedRtl(*face);
}
