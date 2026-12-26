// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/event_loop.h>
#include <nuski/ui/text_controls.h>
#include <nuski/window/software_presenter.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace {
using namespace nuski;
using namespace nuski::window;

void require(bool condition, const char* what) {
    if (!condition) throw std::runtime_error(what);
}

template<class Predicate>
void wait(EventLoop& loop, Window& window, Predicate ready) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(25);
    while (!ready()) {
        require(!window.isClosed(), "Wayland disconnected");
        require(std::chrono::steady_clock::now() < deadline, "Timed out waiting for KWin");
        loop.runOnce(25);
    }
}

constexpr unsigned width = 321, height = 181;

void verifyGeometry(Window& window, float scale) {
    auto surface = window.surfaceHandle();
    require(window.decorationMode() == WindowDecorationMode::System, "Missing system decoration");
    // KWin can reconfigure the logical client area by one pixel as it
    // aligns the decorated frame to the destination output's pixel grid.
    const auto w = window.logicalWidth(), h = window.logicalHeight();
    require(w && h, "Empty logical size");
    require(window.scale() == scale && surface.scale == scale, "Unexpected surface scale");
    require(surface.widthPx == std::lround(w * scale) &&
            surface.heightPx == std::lround(h * scale), "Incorrect buffer rounding");
    require(surface.widthPx == window.physicalWidth() && surface.heightPx == window.physicalHeight(),
            "Surface and window disagree");
}

void verifyResize(const ResizeEvent& event, Window& window) {
    require(event.logicalWidth == window.logicalWidth() && event.logicalHeight == window.logicalHeight(),
            "Wrong logical resize");
    require(event.physicalWidth == window.physicalWidth() && event.physicalHeight == window.physicalHeight(),
            "Wrong physical resize");
    verifyGeometry(window, event.scale);
}

struct Editor {
    EventLoop& loop;
    Window& window;
    ui::UiContext ctx;
    ui::LineEdit edit{"New name"};
    gfx::DrawList list;
    SoftwarePresenter presenter;
    bool focused{};
    std::optional<ResizeEvent> size;

    Editor(EventLoop& events, Window& target, const gfx::FontFace& font)
        : loop(events), window(target), ctx(font, themeTokens(), &events), presenter(target.surfaceHandle()) {
        presenter.setThreadPool(nullptr);
        ctx.window = &window;
        window.setEventCallback([this](const InputEvent& event) {
            if (auto* focus = std::get_if<FocusEvent>(&event)) focused = focus->focused;
            if (auto* resize = std::get_if<ResizeEvent>(&event)) size = *resize;
            ctx.dispatch(edit, event);
        });
    }

    ~Editor() { window.setEventCallback({}); }

    void frame() {
        const auto handle = window.surfaceHandle();
        require(presenter.resize(handle.widthPx, handle.heightPx, handle.scale), "Resize failed");
        ctx.RenderFrame(edit, list, window.logicalWidth(), window.logicalHeight(), handle.scale);
        auto result = presenter.present(list, ctx.glyphs.atlas, ctx.sprites.atlas, {255, 255, 255, 255});
        require(result.ok, "Present failed");
        std::cout << "frame " << handle.scale << ' ' << window.logicalWidth() << 'x'
                  << window.logicalHeight() << ' ' << handle.widthPx << 'x' << handle.heightPx << std::endl;
    }

    void map() {
        wait(loop, window, [&] { return window.isExposed(); });
        verifyGeometry(window, 1.f);
        frame();
        wait(loop, window, [&] { return focused; });
        ctx.focus(&edit);
        edit.select(8, 4);
        size.reset();
        std::cout << "mapped wayland system" << std::endl;
    }

    bool originalSelection() const {
        return edit.text() == "New name" && edit.selectedText() == "name" &&
               edit.anchor() == 8 && edit.cursor() == 4;
    }

    void composition() {
        unsigned changes{};
        auto connection = edit.changed.connect([&](const std::string&) { ++changes; });
        wait(loop, window, [&] { return !edit.preedit().empty(); });
        const bool preserved = !changes && originalSelection();
        std::cout << "preedit " << edit.preedit() << std::endl;
        wait(loop, window, [&] { return edit.text() == "New 名" && edit.preedit().empty(); });
        std::cout << "committed " << edit.text() << ' ' << changes << std::endl;
        require(preserved, "Preedit changed the document or selection");
        require(changes == 1, "Expected one IME replacement");
        edit.undo();
        require(originalSelection(), "IME undo lost selection");
        std::cout << "undo restored selection" << std::endl;
    }

    void transitions() {
        for (float scale : {1.5f, 1.25f, 1.f}) {
            wait(loop, window, [&] { return size.has_value(); });
            verifyResize(*size, window);
            require(size->scale == scale, "Unexpected resize sequence");
            size.reset();
            frame();
        }
    }
};

int run(const char* fontPath, bool ime) {
    auto font = gfx::FontFace::loadFile(fontPath);
    require(font.has_value(), "Missing test font");
    EventLoop loop;
    WindowConfig config;
    config.title = "Nuski Wayland probe";
    config.resizable = false;
    config.width = width;
    config.height = height;
    auto window = Window::createNative(config, loop);
    require(window && window->surfaceHandle().kind == SurfaceKind::Wayland, "Expected native Wayland");
    Editor editor(loop, *window, *font);
    editor.map();
    if (ime) editor.composition();
    else editor.transitions();
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    try {
        const auto* display = std::getenv("WAYLAND_DISPLAY");
        require(argc == 3 && display && std::string_view(display) == "nuski-lab",
                "Launch with the private KWin test runner");
        return run(argv[1], std::string_view(argv[2]) == "--ime");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
