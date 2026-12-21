// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/event_loop.h>
#include <nuski/gfx/font.h>
#include <nuski/gfx/painter.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/ui_context.h>
#include <nuski/window/software_presenter.h>
#include <nuski/window/window.h>
#include <nuski/window/window_manager.h>
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
#include "../src/window/xkb_helper.h"
#endif

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#if defined(__linux__)
#include <filesystem>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace nuski;
using namespace nuski::window;

namespace nuski::window::detail {
void registerSurface(NativeSurfaceHandle, WeakRef<Window>);
} // namespace nuski::window::detail

namespace {

int gFailures = 0;

bool expect(bool condition, const char* message) {
    if (condition) return true;
    ++gFailures;
    std::cerr << "[FAIL] " << message << '\n';
    return false;
}

bool scaleInSaneRange(float s) noexcept {
    return std::isfinite(s) && s >= 0.25f && s <= 16.0f;
}

void checkSaneWindowGeometry(const Window& win, const char* label) {
    expect(scaleInSaneRange(win.scale()), label);
    expect(win.physicalWidth() >= 1u && win.physicalHeight() >= 1u, label);
}

void checkSaneResizeEvent(const ResizeEvent& ev, const char* label) {
    expect(scaleInSaneRange(ev.scale), label);
    expect(ev.physicalWidth >= 1u && ev.physicalHeight >= 1u, label);
}

// W1a: validScale() extreme finite scale clamping & non-zero physical pixel floor
void testExtremeScaleClampingAndPhysicalFloor() {
    struct Case {
        std::uint32_t logicalW;
        std::uint32_t logicalH;
        float scale;
        const char* ctorLabel;
        const char* resizeLabel;
    };
    constexpr Case kCases[] = {
        {800u, 600u, 1e-10f,
         "W1a: ctor scale 1e-10f clamped to [0.25, 16] with >=1px physical floor",
         "W1a: resize scale 1e-10f clamped to [0.25, 16] with >=1px physical floor"},
        {800u, 600u, 1e20f,
         "W1a: ctor scale 1e20f clamped to [0.25, 16] without uint32 overflow to 0",
         "W1a: resize scale 1e20f clamped to [0.25, 16] without uint32 overflow to 0"},
        {1u, 1u, 0.4f,
         "W1a: ctor 1x1 at 0.4f keeps >=1px physical floor",
         "W1a: resize 1x1 at 0.4f keeps >=1px physical floor"},
        {1u, 1u, 0.25f,
         "W1a: ctor 1x1 at 0.25f keeps >=1px physical floor",
         "W1a: resize 1x1 at 0.25f keeps >=1px physical floor"},
    };

    WindowConfig baseCfg;
    baseCfg.width = 800;
    baseCfg.height = 600;
    auto win = Window::createHeadless(baseCfg);
    if (!expect(win != nullptr, "W1a: create base HeadlessWindow")) return;

    ResizeEvent delivered{};
    win->setEventCallback([&](const InputEvent& ev) {
        if (const auto* r = std::get_if<ResizeEvent>(&ev)) delivered = *r;
    });

    for (const auto& c : kCases) {
        WindowConfig cfg;
        cfg.width = c.logicalW;
        cfg.height = c.logicalH;
        cfg.scale = c.scale;
        auto direct = Window::createHeadless(cfg);
        if (expect(direct != nullptr, c.ctorLabel)) {
            checkSaneWindowGeometry(*direct, c.ctorLabel);
        }

        delivered = ResizeEvent{};
        win->injectEvent(ResizeEvent{c.logicalW, c.logicalH, 0u, 0u, c.scale});
        checkSaneWindowGeometry(*win, c.resizeLabel);
        checkSaneResizeEvent(delivered, c.resizeLabel);
    }
}

bool isFiniteNonNegativeRect(gfx::RectF r) noexcept {
    return std::isfinite(r.x) && std::isfinite(r.y) &&
           std::isfinite(r.width) && std::isfinite(r.height) &&
           r.width >= 0.f && r.height >= 0.f;
}

// W1b: solvePopupPlacement() handles NaN / negative / zero bounds safely
void testSolvePopupPlacementInvalidBounds() {
    const float kNan = std::numeric_limits<float>::quiet_NaN();
    const float kInf = std::numeric_limits<float>::infinity();

    struct PlacementCase {
        gfx::RectF anchor;
        gfx::SizeF size;
        gfx::RectF area;
        bool flipX;
        bool flipY;
        const char* label;
    };
    const PlacementCase kCases[] = {
        {{kNan, kNan, 10.f, 10.f}, {80.f, 60.f}, {0.f, 0.f, 800.f, 600.f}, true, true,
         "W1b: NaN anchor origin yields finite non-negative placement"},
        {{40.f, 50.f, kNan, kNan}, {80.f, 60.f}, {0.f, 0.f, 800.f, 600.f}, true, true,
         "W1b: NaN anchor dimensions yield finite non-negative placement"},
        {{40.f, 50.f, 10.f, 10.f}, {kNan, kNan}, {0.f, 0.f, 800.f, 600.f}, true, true,
         "W1b: NaN popup size yields finite non-negative placement"},
        {{40.f, 50.f, 10.f, 10.f}, {-80.f, -60.f}, {0.f, 0.f, 800.f, 600.f}, true, true,
         "W1b: negative popup size clamped to non-negative dimensions"},
        {{40.f, 50.f, 10.f, 10.f}, {80.f, 60.f}, {100.f, 100.f, -200.f, -150.f}, true, true,
         "W1b: negative parent bounds yield finite non-negative placement"},
        {{kNan, kNan, 10.f, 10.f}, {80.f, 60.f}, {100.f, 100.f, -200.f, -150.f}, false, false,
         "W1b: NaN anchor with negative parent bounds yields finite non-negative placement"},
        {{40.f, 50.f, 10.f, 10.f}, {80.f, 60.f}, {0.f, 0.f, 0.f, 0.f}, true, true,
         "W1b: zero parent bounds yield finite non-negative placement"},
        {{kNan, kNan, 0.f, 0.f}, {80.f, 60.f}, {0.f, 0.f, 0.f, 0.f}, false, false,
         "W1b: NaN anchor with zero parent bounds yields finite non-negative placement"},
        {{40.f, 50.f, 10.f, 10.f}, {80.f, 60.f}, {kNan, kInf, -10.f, kNan}, true, true,
         "W1b: NaN/Inf parent bounds yield finite non-negative placement"},
        {{kInf, -kInf, 10.f, 10.f}, {80.f, 60.f}, {0.f, 0.f, 800.f, 600.f}, true, true,
         "W1b: Inf anchor coordinates yield finite non-negative placement"},
    };

    for (const auto& c : kCases) {
        const auto placed = solvePopupPlacement(c.anchor, c.size, c.area, c.flipX, c.flipY);
        expect(isFiniteNonNegativeRect(placed), c.label);
    }
}

class CommitSpyWindow final : public Window, public WeakAnchor {
public:
    WindowDecorationMode mode{WindowDecorationMode::System};
    WindowDecorationMode decorationMode() const noexcept override { return mode; }
    CommitSpyWindow(std::uint32_t w, std::uint32_t h) {
        handle_.kind = SurfaceKind::Xcb;
        handle_.display = this;
        handle_.surface = this;
        handle_.widthPx = w;
        handle_.heightPx = h;
        handle_.scale = 1.f;
        detail::registerSurface(handle_, WeakRef<Window>(*this, *this));
    }
    ~CommitSpyWindow() override { detachLifetime(); }

    NativeSurfaceHandle surfaceHandle() const noexcept override { return handle_; }
    std::uint32_t logicalWidth() const noexcept override { return handle_.widthPx; }
    std::uint32_t logicalHeight() const noexcept override { return handle_.heightPx; }
    std::uint32_t physicalWidth() const noexcept override { return handle_.widthPx; }
    std::uint32_t physicalHeight() const noexcept override { return handle_.heightPx; }
    float scale() const noexcept override { return handle_.scale; }
    void setTitle(std::string_view) override {}
    void setCursor(CursorShape) override {}
    void setImeCursorRect(gfx::RectF) override {}
    void show() override {}
    void hide() override {}
    void close() override { closed_ = true; }
    bool isClosed() const noexcept override { return closed_; }
    void requestFrame() override {}
    void activate(std::string_view) override {}
    void requestActivationToken(std::string_view, std::function<void(std::string)>) override {}
    void setClipboardText(std::string_view) override {}
    std::string clipboardText() const override { return {}; }
    void setEventCallback(EventCallback) override {}
    void injectEvent(const InputEvent&) override {}
    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, std::uint32_t w,
                              std::uint32_t h) override {
        return commitSoftwarePixels(bytes, w, h, {});
    }
    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, std::uint32_t w,
                              std::uint32_t h, std::span<const gfx::RectF> damage) override {
        ++commits;
        if (damage.empty()) ++emptyDamageFullCommits;
        lastDamage.assign(damage.begin(), damage.end());
        return !closed_ && w == handle_.widthPx && h == handle_.heightPx &&
               bytes.size() == std::size_t(w) * h * 4;
    }

    unsigned commits{};
    unsigned emptyDamageFullCommits{};
    std::vector<gfx::RectF> lastDamage;

private:
    NativeSurfaceHandle handle_;
    bool closed_{false};
};

void testDialogDecorations() {
    const auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    expect(face.has_value(), "dialog test font");
    if (!face) return;
    CommitSpyWindow window(400, 250);
    ui::UiContext ctx(*face);
    ctx.window = &window;
    gfx::DrawList draw;
    ui::ModalDialog direct("Document");
    ctx.RenderFrame(direct, draw, 400, 250);
    expect(!direct.heading.parent()->visible && direct.body.bounds.y == 0, "system frame owns root title and close");
    window.mode = WindowDecorationMode::Client;
    ctx.RenderFrame(direct, draw, 400, 250);
    expect(direct.heading.parent()->visible && direct.body.bounds.y > 0, "client frame restored on reconfigure");
    window.mode = WindowDecorationMode::None;
    ctx.RenderFrame(direct, draw, 400, 250);
    expect(!direct.heading.parent()->visible, "explicit frameless host");

    window.mode = WindowDecorationMode::System;
    ui::OverlayStack root;
    auto& base = root.emplace<ui::ModalDialog>("Document");
    ctx.RenderFrame(root, draw, 400, 250);
    auto& overlay = static_cast<ui::ModalDialog&>(root.push(std::make_unique<ui::ModalDialog>("Confirm"), ctx));
    ctx.RenderFrame(root, draw, 400, 250);
    expect(!base.heading.parent()->visible, "base content uses its window frame with an overlay open");
    expect(overlay.heading.parent()->visible, "embedded dialog keeps its own heading");
}

gfx::DrawList makeRectDrawList(bool includeSecondRect) {
    gfx::DrawList list;
    gfx::Painter painter(list);
    painter.fillRoundedRect({8.f, 8.f, 32.f, 32.f}, {}, {220, 40, 60, 255});
    if (includeSecondRect) {
        painter.fillRoundedRect({96.f, 96.f, 16.f, 16.f}, {}, {40, 200, 120, 255});
    }
    return list;
}

void expectPartialDamage(const CommitSpyWindow& spy, float width, float height) {
    expect(spy.lastDamage.size() == 1u, "W1c: modified frame commits single damage rect");
    if (spy.lastDamage.size() == 1u) {
        expect(spy.lastDamage[0].width < width, "W1c: modified frame damage width is partial");
        expect(spy.lastDamage[0].height < height, "W1c: modified frame damage height is partial");
    }
}

// W1c: SoftwarePresenter::present() does NOT perform a 100% full-frame commit on 0-damage frames
void testSoftwarePresenterZeroDamageNoFullCommit() {
    constexpr std::uint32_t kW = 128u;
    constexpr std::uint32_t kH = 128u;
    const gfx::Rgba8 clear{16, 24, 32, 255};

    CommitSpyWindow spy(kW, kH);
    auto presenter = createSoftwarePresenter(spy.surfaceHandle());
    if (!expect(presenter != nullptr, "W1c: createSoftwarePresenter succeeded")) return;

    gfx::SkylineAtlas masks{gfx::AtlasFormat::R8};
    gfx::SkylineAtlas sprites{gfx::AtlasFormat::RGBA8};
    const auto frame1 = makeRectDrawList(false);

    const auto r1 = presenter->present(frame1, masks, sprites, clear);
    expect(r1.ok, "W1c: initial frame succeeds");
    expect(spy.commits == 1u, "W1c: initial frame commits once");
    expect(spy.emptyDamageFullCommits == 0u, "W1c: initial frame does not use empty damage");
    expect(spy.lastDamage.size() == 1u, "W1c: initial frame supplies explicit damage rect");

    // Identical second frame has zero damage: must NOT call commitSoftwarePixels with empty damage
    // (which backends interpret as a 100% full-frame copy/upload).
    const auto r2 = presenter->present(frame1, masks, sprites, clear);
    expect(r2.ok, "W1c: unchanged frame succeeds");
    expect(r2.frameDigest == r1.frameDigest, "W1c: unchanged frame keeps identical digest");
    expect(spy.emptyDamageFullCommits == 0u,
           "W1c: 0-damage unchanged frame must not emit empty-damage full-frame commit");
    expect(spy.commits == 1u,
           "W1c: 0-damage unchanged frame must not perform redundant full-frame commit");

    // Same-size no-op resize must not force a redundant full-frame commit on an unchanged scene.
    expect(presenter->resize(kW, kH, 1.f), "W1c: same-size presenter resize succeeds");
    const auto r3 = presenter->present(frame1, masks, sprites, clear);
    expect(r3.ok, "W1c: post-no-op-resize unchanged frame succeeds");
    expect(r3.frameDigest == r1.frameDigest,
           "W1c: post-no-op-resize unchanged frame keeps same digest");
    expect(spy.commits == 1u,
           "W1c: same-size resize + unchanged frame must not re-commit framebuffer");
    expect(spy.emptyDamageFullCommits == 0u,
           "W1c: same-size resize + unchanged frame must not trigger empty-damage full commit");

    // Modified frame must still commit strictly partial damage.
    const auto frame4 = makeRectDrawList(true);
    const auto r4 = presenter->present(frame4, masks, sprites, clear);
    expect(r4.ok, "W1c: modified frame succeeds");
    expect(r4.frameDigest != r1.frameDigest, "W1c: modified frame produces new digest");
    expect(spy.commits == 2u, "W1c: modified frame performs exactly one incremental commit");
    expect(spy.emptyDamageFullCommits == 0u,
           "W1c: modified frame does not trigger empty-damage full commit");
    expectPartialDamage(spy, float(kW), float(kH));
}

void testHeadlessNoOpResizePreservesCommitContract() {
    WindowConfig cfg;
    cfg.width = 16;
    cfg.height = 16;
    cfg.scale = 1.f;
    auto win = Window::createHeadless(cfg);
    if (!expect(win != nullptr, "W1c: create HeadlessWindow for no-op resize check")) return;

    std::vector<std::uint8_t> pixels(16u * 16u * 4u, 0xABu);
    expect(win->commitSoftwarePixels(pixels, 16u, 16u), "W1c: initial headless pixel commit");

    win->injectEvent(ResizeEvent{16u, 16u, 16u, 16u, 1.f});
    expect(win->logicalWidth() == 16u && win->logicalHeight() == 16u &&
               win->physicalWidth() == 16u && win->physicalHeight() == 16u &&
               win->scale() == 1.f,
           "W1c: same-size headless resize preserves geometry");

    const std::array<gfx::RectF, 1> partial{gfx::RectF{0.f, 0.f, 4.f, 4.f}};
    expect(win->commitSoftwarePixels(pixels, 16u, 16u, partial),
           "W1c: partial pixel commit after same-size resize succeeds");
}

// W1d: WindowManager does NOT mark config.visible = false window as WindowState::Visible
void testWindowManagerHiddenWindowState() {
    HeadlessEventLoop loop;
    WindowManager manager(loop);

    WindowConfig hiddenCfg;
    hiddenCfg.width = 640;
    hiddenCfg.height = 480;
    hiddenCfg.visible = false;

    const auto hidden = manager.createHeadless(hiddenCfg);
    if (!expect(static_cast<bool>(hidden) && manager.get(hidden) != nullptr,
                "W1d: createHeadless(visible=false) returns valid handle")) {
        return;
    }
    expect(manager.state(hidden) != WindowState::Visible,
           "W1d: window created with visible=false must not immediately be WindowState::Visible");
    loop.run();
    expect(manager.state(hidden) != WindowState::Visible,
           "W1d: hidden window stays non-Visible across loop run before show()");

    manager.get(hidden)->show();
    loop.run();
    expect(manager.state(hidden) == WindowState::Visible,
           "W1d: calling show() transitions hidden window to WindowState::Visible");

    WindowConfig visibleCfg;
    visibleCfg.visible = true;
    const auto shown = manager.createHeadless(visibleCfg);
    expect(static_cast<bool>(shown) && manager.state(shown) == WindowState::Visible,
           "W1d: window created with visible=true enters WindowState::Visible");
}

#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
// W2a: XkbHelper maps Numpad keys (KP_0..KP_9, KP_Left..KP_Down, KP_Home, KP_End, KP_Page_Up/Down, KP_Delete)
void testXkbHelperNumpadMapping() {
    struct KeysymCase {
        std::uint32_t sym;
        Key expected;
        const char* label;
    };
    constexpr KeysymCase kCases[] = {
        {0xFFB0u, Key::Digit0, "W2a: KP_0 (0xFFB0) maps to Key::Digit0"},
        {0xFFB1u, Key::Digit1, "W2a: KP_1 (0xFFB1) maps to Key::Digit1"},
        {0xFFB2u, Key::Digit2, "W2a: KP_2 (0xFFB2) maps to Key::Digit2"},
        {0xFFB3u, Key::Digit3, "W2a: KP_3 (0xFFB3) maps to Key::Digit3"},
        {0xFFB4u, Key::Digit4, "W2a: KP_4 (0xFFB4) maps to Key::Digit4"},
        {0xFFB5u, Key::Digit5, "W2a: KP_5 (0xFFB5) maps to Key::Digit5"},
        {0xFFB6u, Key::Digit6, "W2a: KP_6 (0xFFB6) maps to Key::Digit6"},
        {0xFFB7u, Key::Digit7, "W2a: KP_7 (0xFFB7) maps to Key::Digit7"},
        {0xFFB8u, Key::Digit8, "W2a: KP_8 (0xFFB8) maps to Key::Digit8"},
        {0xFFB9u, Key::Digit9, "W2a: KP_9 (0xFFB9) maps to Key::Digit9"},
        {0xFF95u, Key::Home, "W2a: KP_Home (0xFF95) maps to Key::Home"},
        {0xFF96u, Key::Left, "W2a: KP_Left (0xFF96) maps to Key::Left"},
        {0xFF97u, Key::Up, "W2a: KP_Up (0xFF97) maps to Key::Up"},
        {0xFF98u, Key::Right, "W2a: KP_Right (0xFF98) maps to Key::Right"},
        {0xFF99u, Key::Down, "W2a: KP_Down (0xFF99) maps to Key::Down"},
        {0xFF9Au, Key::PageUp, "W2a: KP_Page_Up (0xFF9A) maps to Key::PageUp"},
        {0xFF9Bu, Key::PageDown, "W2a: KP_Page_Down (0xFF9B) maps to Key::PageDown"},
        {0xFF9Cu, Key::End, "W2a: KP_End (0xFF9C) maps to Key::End"},
        {0xFF9Fu, Key::Delete, "W2a: KP_Delete (0xFF9F) maps to Key::Delete"},
    };
    for (const auto& c : kCases) {
        expect(detail::XkbHelper::mapKeysym(c.sym, Key::Unknown) == c.expected, c.label);
    }
}
#endif

#if defined(__linux__)
struct ScopedTempDir {
    std::filesystem::path path;

    ScopedTempDir() {
        char tmpl[] = "/tmp/nuski-dialog-edge-XXXXXX";
        if (char* created = ::mkdtemp(tmpl)) path = created;
    }
    ~ScopedTempDir() {
        if (!path.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    }
    ScopedTempDir(const ScopedTempDir&) = delete;
    ScopedTempDir& operator=(const ScopedTempDir&) = delete;
};

struct ScopedPathEnv {
    bool hadOriginal{false};
    std::string original;

    explicit ScopedPathEnv(const std::string& nextPath) {
        if (const char* current = std::getenv("PATH")) {
            hadOriginal = true;
            original = current;
        }
        ::setenv("PATH", nextPath.c_str(), 1);
    }
    ~ScopedPathEnv() {
        if (hadOriginal) ::setenv("PATH", original.c_str(), 1);
        else ::unsetenv("PATH");
    }
    ScopedPathEnv(const ScopedPathEnv&) = delete;
    ScopedPathEnv& operator=(const ScopedPathEnv&) = delete;
};

bool writeExecutableScript(const std::filesystem::path& file, std::string_view script) {
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(script.data(), static_cast<std::streamsize>(script.size()));
        out.flush();
        if (!out.good()) return false;
    }
    return ::chmod(file.c_str(), 0755) == 0;
}

// W1e (part 1): Linux saveFileDialog succeeds on Zenity 4.x where --confirm-overwrite was removed
void testLinuxSaveFileDialogZenity4() {
    ScopedTempDir dir;
    if (!expect(!dir.path.empty(), "W1e: mkdtemp for zenity 4.x test")) return;

    constexpr std::string_view kZenity4Script =
        "#!/bin/sh\n"
        "for arg in \"$@\"; do\n"
        "  if [ \"$arg\" = \"--confirm-overwrite\" ]; then\n"
        "    printf 'Unknown option --confirm-overwrite\\n' >&2\n"
        "    exit 1\n"
        "  fi\n"
        "done\n"
        "printf '/tmp/saved.txt\\n'\n";
    if (!expect(writeExecutableScript(dir.path / "zenity", kZenity4Script),
                "W1e: write fake zenity 4.x script")) {
        return;
    }

    ScopedPathEnv env(dir.path.string());
    FileDialogOptions opts;
    opts.title = "Save File";
    opts.defaultName = "saved.txt";
    const auto result = saveFileDialog(nullptr, opts);
    expect(result.has_value() && *result == "/tmp/saved.txt",
           "W1e: saveFileDialog succeeds with Zenity 4.x rejecting --confirm-overwrite");
}

// W1e (part 2): Linux saveFileDialog falls back to kdialog when zenity fails with exit 1
void testLinuxSaveFileDialogKdialogFallback() {
    ScopedTempDir dir;
    if (!expect(!dir.path.empty(), "W1e: mkdtemp for kdialog fallback test")) return;

    constexpr std::string_view kFailingZenity =
        "#!/bin/sh\n"
        "printf 'zenity: failed\\n' >&2\n"
        "exit 1\n";
    constexpr std::string_view kFakeKdialog =
        "#!/bin/sh\n"
        "printf '/tmp/kdialog_saved.txt\\n'\n";
    if (!expect(writeExecutableScript(dir.path / "zenity", kFailingZenity),
                "W1e: write failing fake zenity script")) {
        return;
    }
    if (!expect(writeExecutableScript(dir.path / "kdialog", kFakeKdialog),
                "W1e: write fake kdialog script")) {
        return;
    }

    ScopedPathEnv env(dir.path.string());
    FileDialogOptions opts;
    opts.title = "Save File";
    opts.defaultName = "kdialog_saved.txt";
    const auto result = saveFileDialog(nullptr, opts);
    expect(result.has_value() && *result == "/tmp/kdialog_saved.txt",
           "W1e: saveFileDialog falls back to kdialog when zenity exits 1");
}
#endif

void verifyActiveDragAcrossPointerLeave(Window& win, HeadlessEventLoop& loop,
                                        ui::UiContext& ctx, ui::Slider& slider) {
    const float cy = slider.bounds.y + slider.bounds.height * 0.5f;
    const float startX = slider.bounds.x + 30.f;
    const float dragX = slider.bounds.right() - 10.f;
    const float outsideY = slider.bounds.bottom() + 40.f;

    win.injectEvent(PointerMoveEvent{startX, cy, ModNone});
    loop.run();
    expect(ctx.hovered() == &slider, "W1f: hover targets slider");

    win.injectEvent(PointerButtonEvent{startX, cy, MouseButton::Left, true, ModNone, 1});
    loop.run();
    expect(ctx.captured() == &slider && slider.states.pressed,
           "W1f: left press acquires capture on slider");

    const float valueAtPress = slider.value();
    win.injectPlatformEvent(PointerLeaveEvent{});
    loop.run();
    expect(ctx.hovered() == nullptr, "W1f: PointerLeaveEvent clears hover");
    expect(ctx.captured() == &slider && slider.states.pressed,
           "W1f: PointerLeaveEvent preserves active drag capture");

    win.injectEvent(PointerMoveEvent{dragX, outsideY, ModNone});
    loop.run();
    expect(ctx.captured() == &slider, "W1f: capture remains active during out-of-bounds drag");
    expect(slider.value() > valueAtPress + 10.f,
           "W1f: slider drag continues after PointerLeaveEvent");

    const float draggedValue = slider.value();
    win.injectEvent(PointerButtonEvent{dragX, outsideY, MouseButton::Left, false, ModNone, 1});
    loop.run();
    expect(ctx.captured() == nullptr && !slider.states.pressed,
           "W1f: pointer release finishes drag and releases capture");
    expect(std::abs(slider.value() - draggedValue) < 1e-4f,
           "W1f: dragged value remains intact after release");
}

void verifyMinimizeCancelsCapture(Window& win, HeadlessEventLoop& loop,
                                  ui::UiContext& ctx, ui::Slider& slider) {
    const float cy = slider.bounds.y + slider.bounds.height * 0.5f;
    const float startX = slider.bounds.x + 30.f;
    const float dragX = slider.bounds.right() - 10.f;
    const float outsideY = slider.bounds.bottom() + 40.f;

    win.injectEvent(PointerButtonEvent{startX, cy, MouseButton::Left, true, ModNone, 1});
    loop.run();
    expect(ctx.captured() == &slider && slider.states.pressed,
           "W1f: second drag acquires capture before minimize");
    const float valueBeforeMinimize = slider.value();

    win.minimize();
    loop.run();
    expect(ctx.captured() == nullptr,
           "W1f: WindowStateEvent{minimized=true} must cancel active capture");
    expect(!slider.states.pressed,
           "W1f: WindowStateEvent{minimized=true} must clear pressed state");

    win.injectEvent(PointerMoveEvent{dragX, outsideY, ModNone});
    loop.run();
    expect(std::abs(slider.value() - valueBeforeMinimize) < 1e-4f,
           "W1f: pointer move after minimize must not drag cancelled slider");
}

// W1f: HeadlessWindow active drag across PointerLeaveEvent preserves capture; minimize cancels it
void testDragCaptureAcrossPointerLeaveAndMinimize() {
    auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    if (!expect(face.has_value(), "W1f: load test font")) return;

    HeadlessEventLoop loop;
    WindowConfig cfg;
    cfg.width = 300;
    cfg.height = 120;
    auto win = Window::createHeadless(cfg, loop);
    if (!expect(win != nullptr, "W1f: create HeadlessWindow")) return;

    ui::UiContext ctx(*face);
    ctx.window = win.get();

    ui::FlexBox root(ui::Direction::Column);
    auto& slider = root.emplace<ui::Slider>(0.f, 100.f, 20.f, 1.f);
    slider.semanticId = "w1f/slider";

    gfx::DrawList drawList;
    ctx.RenderFrame(root, drawList, 300.f, 120.f, 1.f);

    win->setEventCallback([&](const InputEvent& ev) { (void)ctx.dispatch(root, ev); });
    win->setPlatformEventCallback([&](const PlatformEvent& ev) { (void)ctx.dispatch(root, ev); });

    verifyActiveDragAcrossPointerLeave(*win, loop, ctx, slider);
    verifyMinimizeCancelsCapture(*win, loop, ctx, slider);

    win->setEventCallback({});
    win->setPlatformEventCallback({});
    ctx.window = nullptr;
}

} // namespace

int main() {
    testDialogDecorations();
    testExtremeScaleClampingAndPhysicalFloor();
    testSolvePopupPlacementInvalidBounds();
    testSoftwarePresenterZeroDamageNoFullCommit();
    testHeadlessNoOpResizePreservesCommitContract();
    testWindowManagerHiddenWindowState();
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
    testXkbHelperNumpadMapping();
#endif
#if defined(__linux__)
    testLinuxSaveFileDialogZenity4();
    testLinuxSaveFileDialogKdialogFallback();
#endif
    testDragCaptureAcrossPointerLeaveAndMinimize();

    if (gFailures > 0) {
        std::cerr << "test_os_edge_cases_window: " << gFailures << " failure(s)\n";
        return 1;
    }
    return 0;
}
