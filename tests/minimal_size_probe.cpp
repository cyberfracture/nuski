// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/event_loop.h>
#include <nuski/gfx/font.h>
#include <nuski/gpu/gpu_presenter.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/layout.h>
#include <nuski/ui/ui_context.h>
#include <nuski/window/window.h>

#include <iostream>

int main() {
    nuski::HeadlessEventLoop loop;
    nuski::window::WindowConfig config;
    config.title = "Nuski Minimal";
    config.width = 640;
    config.height = 360;
    config.renderer = nuski::window::RendererPolicy::GpuFirst;
    auto window = nuski::window::Window::createHeadless(config, loop);
    if (!window) return 1;

    auto face = nuski::gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    if (!face) return 2;

    nuski::ui::UiContext ctx(std::move(*face), nuski::themeTokens(), &loop);
    auto presenter = nuski::gpu::createPresenter(
        window->surfaceHandle(), config.renderer, window.get());
    if (!presenter) return 3;
    ctx.window = window.get();
    ctx.presenter = presenter.get();

    nuski::ui::FlexBox root(nuski::ui::Direction::Column);
    root.semanticId = "root";
    root.padding = 16.0F;
    root.gap = 8.0F;
    auto& title = root.emplace<nuski::ui::Label>("Nuski Minimal Probe");
    title.semanticId = "title";
    auto& btn = root.emplace<nuski::ui::Button>("Click");
    btn.semanticId = "action";
    int clicks = 0;
    auto conn = btn.clicked.connect([&clicks]() { ++clicks; });
    (void)conn;

    nuski::gfx::DrawList frame;
    if (!presenter->resize(window->physicalWidth(), window->physicalHeight(), window->scale())) return 4;
    ctx.RenderFrame(root, frame, float(window->logicalWidth()), float(window->logicalHeight()), window->scale());
    presenter->present(frame, ctx.glyphs.atlas, ctx.sprites.atlas, ctx.rgba(ctx.theme.window));
    std::cout << "minimal_prims=" << frame.prims().size() << " clicks=" << clicks << '\n';
    return frame.prims().empty() ? 5 : 0;
}
