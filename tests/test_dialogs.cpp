// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/dialogs/color_picker_dialog.h>
#include <nuski/dialogs/font_picker_dialog.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/rich_controls.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace nuski;
using namespace nuski::ui;
using namespace nuski::dialogs;

void check(bool ok, std::source_location at = std::source_location::current()) {
    if (!ok) throw std::runtime_error("test_dialogs line " + std::to_string(at.line()));
}

template<class T>
T& control(Widget& root, std::string_view id) {
    auto* widget = dynamic_cast<T*>(root.find(id));
    check(widget != nullptr);
    return *widget;
}

struct Scene {
    UiContext ctx{gfx::FontFace::loadFile(NUSKI_TEST_FONT).value()};
    OverlayStack root;
    gfx::DrawList list;
    gfx::SoftwareBackend renderer;

    Scene() {
        check(renderer.resize(800, 640, gfx::FramebufferFormat::RGBA8));
        frame();
    }

    void frame() { ctx.RenderFrame(root, list, 800, 640); }

    template<class Dialog>
    Dialog& open(std::unique_ptr<Dialog> dialog) {
        auto& result = *dialog;
        root.push(std::move(dialog), ctx);
        frame();
        return result;
    }

    std::uint64_t render() {
        frame();
        check(!list.prims().empty());
        renderer.render(list, ctx.glyphs.atlas, ctx.sprites.atlas);
        return renderer.frameDigest();
    }

    std::uint64_t specimenPixels() {
        render();
        const auto box = inset(control<Widget>(root, "font/specimen").bounds, 12, 8);
        check(!box.empty());
        const auto pixels = renderer.pixels();
        std::uint64_t sum = 0;
        for (unsigned y = unsigned(box.y); y < unsigned(box.bottom()); ++y)
            for (unsigned x = unsigned(box.x); x < unsigned(box.right()); ++x)
                sum += pixels[(y * renderer.width() + x) * 4];
        return sum;
    }

    void key(Key code) {
        KeyEvent event;
        event.key = code;
        event.pressed = true;
        check(ctx.dispatch(root, event));
    }

    void press(float x, float y, bool down) {
        check(ctx.dispatch(root, PointerButtonEvent{x, y, MouseButton::Left, down}));
    }

    void click(std::string_view id) {
        const auto b = control<Widget>(root, id).bounds;
        const float x = b.x + b.width / 2, y = b.y + b.height / 2;
        press(x, y, true);
        press(x, y, false);
    }

    void drag(Widget& w, float x, float y) {
        const auto b = w.bounds;
        check(!b.empty());
        press(b.x + 2, b.y + 2, true);
        check(ctx.captured() == &w);
        check(ctx.dispatch(root, PointerMoveEvent{x, y}));
        press(x, y, false);
        check(!ctx.captured());
    }
};

void colorInputs() {
    ColorPickerDialog d;
    int changes = 0;
    auto connection = d.colorChanged.connect([&](Color c) {
        ++changes;
        check(c == d.selectedColor());
    });
    check(d.setHex("#00aaCC80"));
    check(d.selectedColor() == Color{0, 170, 204, 128});
    check(d.alphaEnabled());
    d.setColor(d.selectedColor());
    for (auto bad : {"", "AA0099", "#12345", "#GG00FF", "#1234567", "#ff00aa0x", "#-12345"}) {
        check(!d.setHex(bad));
    }
    check(changes == 1);
    auto& hex = control<LineEdit>(d, "color/hex");
    check(hex.text() == "#00AACC80");
    hex.setText("#012345");
    check(d.selectedColor() == Color{1, 35, 69});
    hex.insert("40");
    check(d.selectedColor() == Color{1, 35, 69, 64});
    control<LineEdit>(d, "color/red").setText("255");
    control<LineEdit>(d, "color/green").setText("0");
    control<LineEdit>(d, "color/blue").setText("17");
    check(hex.text() == "#FF001140");
    control<LineEdit>(d, "color/blue").setText("256");
    check(d.selectedColor().b == 17);
    auto& alpha = control<Slider>(d, "color/alpha");
    alpha.setValue(-1);
    check(d.selectedColor().a == 0);
    alpha.setValue(999);
    check(d.selectedColor().a == 255);
    alpha.setValue(13);
    control<CheckBox>(d, "color/alpha-enabled").setChecked(false);
    check(!alpha.states.enabled && d.selectedColor().a == 255);
    check(hex.text() == "#FF0011");
}

void colorGestures() {
    Scene s;
    auto& d = s.open(std::make_unique<ColorPickerDialog>(Color{255, 0, 0}));
    auto& plane = control<Widget>(d, "color/sv");
    auto& hue = control<Widget>(d, "color/hue");
    const auto before = s.render();
    const auto b = plane.bounds;
    s.drag(plane, b.right() + 12, b.y - 5);
    check(d.selectedColor() == Color{255, 0, 0});
    s.drag(hue, hue.bounds.x + hue.bounds.width / 3, hue.bounds.y + 2);
    check(d.selectedColor() == Color{0, 255, 0});
    s.drag(plane, b.x + b.width / 2, b.y + b.height / 2);
    check(d.selectedColor() == Color{64, 128, 64});
    s.key(Key::Right);
    check(d.selectedColor().r < 64);
    s.key(Key::Up);
    check(d.selectedColor().g > 128);
    check(before != s.render());
    s.press(b.x + 1, b.y + 1, true);
    s.ctx.cancelCapture();
    const auto prior = d.selectedColor();
    s.ctx.dispatch(s.root, PointerMoveEvent{b.right() - 1, b.bottom() - 1});
    check(d.selectedColor() == prior);
    s.click("color/swatch/FFFFFF");
    check(d.selectedColor() == Color{255, 255, 255});
}

void hsvRoundTrips() {
    Scene s;
    auto& d = s.open(std::make_unique<ColorPickerDialog>());
    auto& hue = control<Widget>(d, "color/hue");
    s.ctx.focus(&hue);
    for (Color c : std::vector<Color>{{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {242, 21, 92, 17},
                                       {15, 80, 120}, {127, 127, 127}, {0, 0, 0}}) {
        d.setColor(c);
        s.key(Key::Right);
        s.key(Key::Left);
        check(d.selectedColor() == c);
    }
}

void contrastChecks() {
    Scene s;
    auto& d = s.open(std::make_unique<ColorPickerDialog>(Color{0, 0, 0, 0}));
    check(!d.contrastRatio());
    d.setContrastTarget({255, 255, 255});
    auto& badge = control<StatusPill>(d, "color/badge");
    check(d.contrastRatio() == 1. && badge.accessibleName == "Fail");
    s.frame();
    s.click("color/fix");
    check(d.contrastRatio().value() >= 4.5 && badge.accessibleName == "Pass");
    const Color fixed = d.selectedColor();
    d.autoFixContrast();
    check(d.selectedColor() == fixed);
    d.setColor({0, 0, 0});
    check(d.contrastRatio() == 21.);
    d.setContrastTarget({120, 120, 120}, 21.);
    d.autoFixContrast();
    check(badge.accessibleName == "Fail");
    d.clearContrastTarget();
    check(!d.contrastRatio() && !badge.parent()->visible);
}

void colorSignals() {
    Scene s;
    int accepted = 0;
    auto& d = s.open(std::make_unique<ColorPickerDialog>());
    auto connection = d.colorAccepted.connect([&](Color color) {
        ++accepted;
        check(color == Color{51, 68, 85});
        d.accept();
    });
    auto& input = control<LineEdit>(d, "color/hex");
    s.ctx.focus(&input);
    input.setText("#33445x");
    s.key(Key::Return);
    check(s.root.top() == &d);
    input.setText("#334455");
    s.click("color/accept");
    check(accepted == 1 && !s.root.top());
    s.frame();
    auto& cancelled = s.open(std::make_unique<ColorPickerDialog>());
    auto cancel = cancelled.colorAccepted.connect([&](Color) { ++accepted; });
    s.key(Key::Escape);
    check(!s.root.top() && accepted == 1);
}

std::vector<FontOption> options() {
    return {{"Reader", NUSKI_TEST_FONT, false}, {"Reader", "missing-bold.ttf", false, 700},
            {"Terminal", NUSKI_TEST_FONT, true}, {"Écran", "missing.ttf", false}};
}

void fontFilters() {
    FontPickerDialog d;
    d.setFonts(options());
    auto& search = control<LineEdit>(d, "font/search");
    auto& families = control<VirtualList>(d, "font/families");
    auto& mono = control<CheckBox>(d, "font/monospace");
    check(families.items().size() == 3);
    search.setText("éCR");
    check(families.items().size() == 1 && d.selectedFont().family == "Écran");
    mono.setChecked(true);
    check(families.items().empty() && d.selectedFont().family.empty());
    check(!control<Button>(d, "font/accept").states.enabled);
    search.setText("TERM");
    check(d.selectedFont().family == "Terminal" && d.selectedFont().monospaceOnly);
    d.setSelection({"Reader", "missing-bold.ttf", 100.f, false});
    check(search.text().empty() && d.selectedFont().weight == 700);
    check(d.selectedFont().sizePt == 48);
    auto& size = control<SpinBox>(d, "font/size");
    size.setValue(-8);
    check(d.selectedFont().sizePt == 8);
    d.setSelection({"Terminal", "", std::numeric_limits<float>::quiet_NaN(), true});
    check(d.selectedFont().sizePt == 14 && d.selectedFont().path == NUSKI_TEST_FONT);
    d.setFonts({});
    check(families.items().empty() && d.selectedFont().path.empty());
}

void fontPreview() {
    Scene s;
    auto dialog = std::make_unique<FontPickerDialog>();
    dialog->setSelection({"Reader", NUSKI_TEST_FONT, 16.f, false});
    dialog->setFonts(options());
    auto& d = s.open(std::move(dialog));
    const auto count = s.ctx.fontCollection(false).faceCount();
    const auto before = s.specimenPixels();
    check(before == s.specimenPixels());
    auto& specimen = control<Widget>(d, "font/specimen");
    check(specimen.value.starts_with("Aa"));
    auto& size = control<SpinBox>(d, "font/size");
    size.setValue(36);
    check(before != s.specimenPixels());
    s.ctx.focus(&control<VirtualList>(d, "font/weights"));
    s.key(Key::Down);
    check(d.selectedFont().weight == 700);
    check(specimen.value == "Preview unavailable");
    s.render();
    s.key(Key::Up);
    check(d.selectedFont().weight == 400);
    check(specimen.value.starts_with("Aa"));
    check(s.ctx.fontCollection(false).faceCount() == count);
}

void replaceSelection() {
    FontPickerDialog d;
    d.setFonts(options());
    int updates = 0;
    auto connection = d.fontChanged.connect([&](FontSelection font) {
        ++updates;
        if (font.family == "Terminal") d.setFonts({{"Only face", NUSKI_TEST_FONT}});
    });
    d.setSelection({"Terminal", "", 19.f, false});
    check(updates == 2 && d.selectedFont().family == "Only face");
    check(control<VirtualList>(d, "font/families").items().size() == 1);
    d.setFonts({{"Bad path", std::string("file\0.ttf", 9)}, {"", ""}});
    check(d.selectedFont().family.empty());
    ColorPickerDialog color;
    auto live = color.colorChanged.connect([&](Color c) {
        if (c.a == 0) color.setAlphaEnabled(false);
    });
    color.setColor({13, 25, 56, 0});
    check(color.selectedColor() == Color{13, 25, 56});
    check(control<LineEdit>(color, "color/hex").text() == "#0D1938");
}

void fontSignals() {
    Scene s;
    auto dialog = std::make_unique<FontPickerDialog>();
    dialog->setFonts(options());
    auto& d = s.open(std::move(dialog));
    int accepted = 0, changed = 0;
    auto live = d.fontChanged.connect([&](FontSelection f) {
        ++changed;
        check(f == d.selectedFont());
    });
    auto done = d.fontAccepted.connect([&](FontSelection f) {
        ++accepted;
        check(f.family == "Terminal");
    });
    auto& search = control<LineEdit>(d, "font/search");
    search.setText("no match");
    s.ctx.focus(&search);
    s.key(Key::Return);
    check(s.root.top() == &d);
    search.setText("");
    s.key(Key::Down);
    check(changed == 3 && d.selectedFont().family == "Terminal");
    s.ctx.focus(&control<VirtualList>(d, "font/families"));
    s.key(Key::Return);
    check(accepted == 1 && !s.root.top());
    s.frame();
    auto other = std::make_unique<FontPickerDialog>();
    other->setFonts({});
    auto& cancelled = s.open(std::move(other));
    auto cancel = cancelled.fontAccepted.connect([&](FontSelection) { ++accepted; });
    s.click("font/cancel");
    check(accepted == 1 && !s.root.top());
}
} // namespace

int main() {
    colorInputs();
    colorGestures();
    hsvRoundTrips();
    contrastChecks();
    colorSignals();
    fontFilters();
    fontPreview();
    replaceSelection();
    fontSignals();
}
