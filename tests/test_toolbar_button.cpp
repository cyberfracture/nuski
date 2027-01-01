// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/toolbar_button.h>
#include <nuski/ui/app_icon.h>
#include <nuski/core/fs.h>
#include <fstream>

#include <algorithm>
#include <iostream>
#include <limits>
#include <source_location>
#include <stdexcept>

namespace {
using namespace nuski;
using namespace nuski::ui;

void check(bool condition, std::source_location at = std::source_location::current()) {
    if (!condition) throw std::runtime_error(std::string(at.file_name()) + ":" + std::to_string(at.line()));
}

gfx::Image stripe() {
    gfx::Image image{3, 3, {}};
    for (unsigned i = 0; i < 9; ++i)
        image.pixels.insert(image.pixels.end(), {200, 40, 90, std::uint8_t(i % 3 == 1 ? 255 : 0)});
    return image;
}

struct Icons {
    std::filesystem::path dir = std::filesystem::temp_directory_path() / ("toolbar-" + core::uuidV4());
    ~Icons() {
        std::error_code ignored;
        std::filesystem::remove_all(dir, ignored);
    }
    void write(const std::filesystem::path& file, unsigned side) {
        std::filesystem::create_directories(file.parent_path());
        const auto png = gfx::encodePng({side, side, std::vector<std::uint8_t>(side * side * 4, 255)});
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
        check(out.good());
    }
};

void applicationIcons() {
    Icons files;
    const auto assets = files.dir / "share/editor";
    files.write(assets / "icons/16.png", 16);
    files.write(assets / "icons/20.png", 8);
    files.write(assets / "editor-32.png", 32);
    files.write(files.dir / "share/icons/hicolor/128x128/apps/editor.png", 128);
    AppIcon icon;
    icon.load(assets, "editor");
    check(icon.image(10).width == 16);
    check(icon.image(17).width == 32);
    check(icon.image(32).width == 32);
    check(icon.image(300).width == 128);
    icon.load(assets, "../editor");
    check(!icon.image(16).width);
    files.write(assets / "flat/note.png", 40);
    icon.load(assets / "flat", "note");
    check(icon.image(16).width == 40);
    std::ofstream(assets / "flat/note.png") << "not an image";
    icon.load(assets / "flat", "note");
    check(!icon.image(16).width);
}

void scaling() {
    const auto png = gfx::encodePng(stripe());
    const auto source = gfx::decodePng(png);
    check(source.has_value());
    // A center line covers one third of both destination columns. The
    // small-icon weight increases the resulting alpha from 85 to 106.
    const auto small = toolbarIconMask(*source, 2);
    check(small.width == 2 && small.height == 2);
    check(small.pixels == std::vector<std::uint8_t>({106, 106, 106, 106}));
    const gfx::Image wide{2, 1, {255, 255, 255, 0, 0, 0, 0, 131}};
    check(toolbarIconMask(wide, 2).pixels == std::vector<std::uint8_t>({0, 131}));
    const auto enlarged = toolbarIconMask(wide, 4);
    check(enlarged.width == 4 && enlarged.height == 2);
    check(enlarged.pixels == std::vector<std::uint8_t>({0, 0, 131, 131, 0, 0, 131, 131}));
}

void invalidImages() {
    check(toolbarIconMask({}, 16).pixels.empty());
    check(toolbarIconMask({1, 2, {1, 2, 3, 4}}, 16).pixels.empty());
    constexpr auto huge = std::numeric_limits<unsigned>::max();
    check(toolbarIconMask({huge, huge, {}}, 16).pixels.empty());
    check(toolbarIconMask(stripe(), 0).pixels.empty());
    check(toolbarIconMask(stripe(), huge).pixels.empty());
}

struct Scene {
    UiContext context;
    FlexBox root;
    ToolbarButton& button = root.emplace<ToolbarButton>("Open");
    gfx::DrawList list;

    explicit Scene(const gfx::FontFace& face) : context(face) {
        root.align = Align::Center;
        button.semanticId = "tools/open";
        button.setIconImage("tools/open", stripe());
    }

    gfx::DrawPrim icon(float scale = 1.f) {
        context.RenderFrame(root, list, 100, 60, scale);
        const auto prims = list.prims();
        const auto it = std::ranges::find(prims, std::uint8_t(gfx::PrimKind::GlyphMask), &gfx::DrawPrim::kind);
        check(it != prims.end());
        return *it;
    }
};

void metrics(const gfx::FontFace& face) {
    Scene scene(face);
    const auto standard = scene.icon(1.25f);
    check(standard.x1 - standard.x0 == 25 && scene.button.bounds.width == 32);
    scene.context.setUiDensity(UiDensity::Comfortable);
    const auto roomy = scene.icon(2);
    check(roomy.x1 - roomy.x0 == 44 && scene.button.bounds.width == 36);
    scene.context.setUiDensity(UiDensity::Compact);
    const auto compact = scene.icon();
    check(compact.x1 - compact.x0 == 18 && scene.button.bounds.width == 29);
}

void states(const gfx::FontFace& face, Theme theme) {
    Scene scene(face);
    auto& button = scene.button;
    const auto tokens = themeTokens(theme);
    scene.context.setTheme(tokens);
    check(scene.icon().fill_rgba == tokens.text.rgba8());
    check(button.variant == ButtonVariant::Ghost);
    button.tinted = true;
    const auto tinted = Color::fromRgba8(scene.icon().fill_rgba);
    check(tinted != tokens.text && contrast(tinted, tokens.window) >= 3);
    button.tinted = false;
    button.hovered = true;
    check(scene.icon().fill_rgba != tokens.text.rgba8());
    button.hovered = false;
    button.framed = true;
    scene.icon();
    check(button.variant == ButtonVariant::Tonal);
    button.states.selected = true;
    button.tinted = true;
    const auto selected = Color::fromRgba8(scene.icon().fill_rgba);
    check(button.variant == ButtonVariant::Primary && contrast(selected, tokens.accent) >= 3);
    scene.root.states.enabled = false;
    check(scene.icon().fill_rgba == tokens.textDisabled.rgba8());
}

void commands(const gfx::FontFace& face) {
    Scene scene(face);
    auto& button = scene.button;
    check(button.hasMask() && button.role == SemanticRole::Button);
    check(button.accessibleName == "Open" && button.tooltip == "Open");
    button.tooltip = "Open a document    Ctrl+O";
    check(button.focusable() && button.accessibleName == "Open");
    int calls = 0;
    button.keep(button.clicked.connect([&] { ++calls; }));
    button.activate(scene.context);
    button.setLoading(true);
    button.activate(scene.context);
    button.setLoading(false);
    button.states.enabled = false;
    button.activate(scene.context);
    check(calls == 1);
    button.setIconImage("tools/open", {});
    check(!button.hasMask());
    scene.icon(); // Initial from the accessible name remains visible.
}
} // namespace

int main() {
    try {
        applicationIcons();
        scaling();
        invalidImages();
        const auto font = nuski::gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(font.has_value());
        metrics(*font);
        states(*font, Theme::Daylight);
        states(*font, Theme::Midnight);
        commands(*font);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
