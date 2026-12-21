// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/layout.h>
#include <nuski/ui/text_controls.h>

#include <algorithm>
#include <array>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>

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
} // namespace

int main() {
    const auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    if (!face) throw std::runtime_error("Missing test font");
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
}
