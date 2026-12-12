#include <nuski/window/window.h>
#include <nuski/gfx/painter.h>

#include <array>
#include <cstdlib>
#include <iostream>

using namespace nuski;
using namespace nuski::window;

namespace {
void require(bool condition, const char* message) {
    if (condition) return;
    std::cerr << message << '\n';
    std::abort();
}

void lifecycle() {
    WindowConfig config;
    config.width = 101;
    config.height = 42;
    config.scale = 1.5f;
    auto window = Window::createHeadless(config);
    auto handle = window->surfaceHandle();
    require(handle.kind == SurfaceKind::Headless && !handle.display && !handle.surface, "native handles");
    require(handle.widthPx == 152 && handle.heightPx == 63 && handle.scale == 1.5f, "initial size");
    require(!window->isClosed() && window->logicalWidth() == 101, "initial state");
    window->setTitle("Test");
    window->setCursor(CursorShape::Text);
    window->setImeCursorRect({4,5,1,10});
    window->setClipboardText("héllo 🪟");
    auto other = Window::createHeadless({});
    require(window->clipboardText() == "héllo 🪟" && other->clipboardText().empty(), "local clipboard");
    bool called{};
    window->requestActivationToken("test", [&](auto token) { called = token.empty(); });
    require(called, "activation callback");

    std::vector<InputEvent> events;
    window->setEventCallback([&](const InputEvent& event) { events.push_back(event); });
    window->hide();
    window->requestFrame();
    require(events.empty(), "hidden frame");
    window->show();
    window->activate();
    window->close();
    window->close();
    window->requestFrame();
    require(window->isClosed() && events.size() == 3, "terminal close");
    require(std::holds_alternative<PaintEvent>(events[0]), "paint");
    require(std::get<FocusEvent>(events[1]).focused, "focus");
    require(std::holds_alternative<CloseEvent>(events[2]), "close");
}

void injection() {
    auto window = Window::createHeadless({});
    const std::array<InputEvent, std::variant_size_v<InputEvent>> events{
        PointerMoveEvent{1,2,ModShift}, PointerButtonEvent{2,3,MouseButton::Right,true,ModCtrl,2},
        ScrollEvent{1,2,-1,3}, KeyEvent{Key::A,30,true,false,ModNone,"a"},
        TextInputEvent{"文"}, ImePreeditEvent{"abc",1,2}, ResizeEvent{17,11,0,0,2},
        FocusEvent{false}, PaintEvent{}, CloseEvent{}};
    std::vector<InputEvent> delivered;
    window->setEventCallback([&](const auto& event) { delivered.push_back(event); });
    for (auto& event : events) window->injectEvent(event);
    require(delivered.size() == events.size(), "all variants delivered synchronously");
    for (unsigned i = 0; i < events.size(); ++i)
        require(events[i].index() == delivered[i].index(), "event order");
    require(std::get<PointerButtonEvent>(delivered[1]).clickCount == 2, "button count");
    require(std::get<KeyEvent>(delivered[3]).text == "a", "key text");
    require(std::get<TextInputEvent>(delivered[4]).text == "文", "committed input");
    require(std::get<ImePreeditEvent>(delivered[5]).cursorEnd == 2, "preedit");
    require(std::get<ResizeEvent>(delivered[6]).physicalWidth == 34, "computed resize");
    require(window->physicalHeight() == 22 && window->logicalHeight() == 11, "updated height");
    require(window->scale() == 2 && window->isClosed(), "injected close");
}

void framebuffer() {
    auto window = Window::createHeadless({});
    window->injectEvent(ResizeEvent{2,2,3,3,1.5f});
    std::array<std::uint8_t, 36> bytes{};
    require(window->commitSoftwarePixels(bytes,3,3), "BGRA frame");
    require(!window->commitSoftwarePixels(bytes,1,9), "frame shape mismatch");
    require(!window->commitSoftwarePixels(std::span(bytes).first(35),3,3), "short frame");
    window->close();
    require(!window->commitSoftwarePixels(bytes,3,3), "closed frame");
}

struct Scene {
    gfx::SkylineAtlas masks{gfx::AtlasFormat::R8};
    gfx::SkylineAtlas sprites{gfx::AtlasFormat::RGBA8};
    gfx::DrawList list;
    Scene() {
        auto mask = masks.allocate(1,1);
        auto sprite = sprites.allocate(1,1);
        require(mask && masks.write(*mask, std::array<std::uint8_t,1>{255}), "write mask");
        require(sprite && sprites.write(*sprite, std::array<std::uint8_t,4>{7,27,47,255}), "write sprite");
        gfx::Painter painter(list);
        painter.fillRoundedRect({0,0,4,4}, {}, {240,20,10,255});
        painter.drawGlyph({4,0,4,4}, *mask, {10,220,30,255}, 0);
        painter.drawSprite({8,0,4,4}, *sprite, {255,255,255,255}, 0);
    }
    PresentResult present(Presenter& presenter) {
        return presenter.present(list, masks, sprites, {12,34,56,255});
    }
};

void verifyPixels(Presenter& presenter, unsigned width, unsigned height) {
    std::vector<std::uint8_t> out;
    unsigned w{}, h{};
    require(presenter.readbackRgba(out,w,h), "readback");
    require(w == width && h == height && out.size() == w * h * 4, "readback dimensions");
    auto pixel = [&](unsigned x) {
        auto offset = 4 * (w + x);
        return gfx::Rgba8{out[offset],out[offset+1],out[offset+2],out[offset+3]};
    };
    require(pixel(1) == gfx::Rgba8{240,20,10,255}, "rectangle RGBA");
    require(pixel(5) == gfx::Rgba8{10,220,30,255}, "glyph RGBA");
    require(pixel(9) == gfx::Rgba8{7,27,47,255}, "sprite RGBA");
    require(pixel(13) == gfx::Rgba8{12,34,56,255}, "clear RGBA");
}

void software() {
    auto window = Window::createHeadless(WindowConfig{.width=16,.height=8});
    auto presenter = createSoftwarePresenter(window->surfaceHandle());
    Scene scene;
    auto first = scene.present(*presenter);
    require(!presenter->isGpu() && first.ok && !first.usedGpu && first.frameDigest, "CPU frame");
    verifyPixels(*presenter, 16, 8);
    require(first.frameDigest == scene.present(*presenter).frameDigest, "stable digest");
    require(!presenter->resize(0,1,1) && !scene.present(*presenter).ok, "empty framebuffer");
    require(presenter->resize(32,16,2) && scene.present(*presenter).ok, "resize");
    verifyPixels(*presenter, 32, 16);
}

void theme() {
    const auto info = querySystemTheme();
    require(std::isfinite(info.uiFontSizePt) && info.uiFontSizePt > 0, "font size");
    require(std::isfinite(contrast(info.text, info.windowBg)), "theme colors");
}

int virtualWayland() {
    const char* name = std::getenv("WAYLAND_DISPLAY");
    if (!name || !std::string_view(name).starts_with("nuski-virt-") || std::getenv("WAYLAND_SOCKET")) {
        std::cerr << "Use scripts/run_virtual_wayland.py test_window --wayland\n";
        return 2;
    }
    EventLoop loop;
    auto window = Window::createNative({}, loop);
    require(window && window->surfaceHandle().kind == SurfaceKind::Wayland, "virtual Wayland");
    auto presenter = createSoftwarePresenter(window->surfaceHandle());
    Scene scene;
    for (int i = 0; i < 4; ++i) require(scene.present(*presenter).ok, "submit queued frames");
    verifyPixels(*presenter, window->physicalWidth(), window->physicalHeight());
    for (int i = 0; i < 12; ++i) loop.runOnce(20);
    require(!window->isClosed(), "Wayland disconnect");
    require(presenter->resize(window->physicalWidth(),window->physicalHeight(),window->scale()),
            "Wayland resize");
    require(scene.present(*presenter).ok, "present after release");
    window.reset();
    require(!scene.present(*presenter).ok, "expired surface");
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--wayland") return virtualWayland();
    if (argc != 1) return 2;
    lifecycle();
    injection();
    framebuffer();
    software();
    theme();
    return 0;
}
