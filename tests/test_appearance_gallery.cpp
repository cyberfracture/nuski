// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/dialogs/appearance_gallery.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/text_controls.h>

#include <source_location>
#include <stdexcept>

namespace {
using namespace nuski;
using namespace nuski::ui;

void check(bool ok, std::source_location line = std::source_location::current()) {
    if (!ok) throw std::runtime_error("Gallery test at " + std::to_string(line.line()));
}

struct Scene {
    UiContext context{gfx::FontFace::loadFile(NUSKI_TEST_FONT).value()};
    OverlayStack root;
    gfx::DrawList draw;
    appearance::Library state;
    int commits{};
    int samples{};

    void frame(int width = 920) { context.RenderFrame(root, draw, width, 620); }

    void open() {
        frame();
        appearance::GalleryOptions options;
        options.contentTitle = "Reading";
        options.baseSize = 13;
        options.colorLabels["accent"] = "Page accent";
        options.sample = [this](gfx::Painter&, UiContext&, gfx::RectF, const appearance::Scheme&) {
            ++samples;
        };
        appearance::gallery(root, context, state, [this](const auto& library, bool commit) {
            state = library;
            if (commit) ++commits;
        }, options);
        frame();
    }
    void click(const char* id) {
        auto* button = dynamic_cast<Button*>(root.find(id));
        check(button && button->visible && button->states.enabled);
        button->activate(context);
        frame();
    }
};

void rollback() {
    Scene s;
    s.state.current.theme = "graphite";
    s.open();
    check(s.samples > 0);
    s.click("theme/daylight");
    check(s.state.current.theme == "daylight");
    s.click("appearance/controls");
    s.click("appearance/density/compact");
    check(s.state.current.controls.density == UiDensity::Compact);
    s.click("appearance/colors");
    check(s.root.find("appearance/color/accent")->accessibleName == "Page accent");
    s.click("appearance/reading");
    s.click("appearance/larger");
    check(s.state.current.zoom == 108);
    s.click("themes/cancel");
    check(s.state.current.theme == "graphite" && s.state.current.zoom == 100);
    check(!s.root.top() && !s.commits);
}

void limitZoom() {
    Scene s;
    s.state.current.theme = "graphite";
    s.state.current.zoom = 20;
    s.state.saved["Small"] = s.state.current;
    const auto saved = s.state;
    s.open();
    check(!s.root.find("theme/daylight")->focusable());
    s.click("theme/daylight");
    check(s.state.current.zoom == 56);
    s.click("themes/cancel");
    check(s.state == saved);
    s.open();
    s.click("themes/apply");
    check(s.state.current.zoom == 56 && s.state.saved == saved.saved);
}

void applyPreset() {
    Scene s;
    s.state.current.theme = "daylight";
    s.open();
    s.frame(480);
    s.click("appearance/presets");
    auto* name = dynamic_cast<LineEdit*>(s.root.find("appearance/preset-name"));
    check(name != nullptr);
    name->setText("   Desk   ");
    s.click("appearance/save");
    s.click("appearance/defaults");
    s.click("themes/apply");
    check(s.commits == 1 && s.state.current.theme == "graphite");
    check(s.state.saved.at("Desk").theme == "daylight");
}
} // namespace

int main() {
    rollback();
    limitZoom();
    applyPreset();
}
