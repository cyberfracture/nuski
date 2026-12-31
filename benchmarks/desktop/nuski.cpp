// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "cadence.h"
#ifdef NUSKI_METAL_PROBE
#include "../metal/samples.h"
#include "../../src/gpu/metal_probe.h"
#endif
#include "../../src/gpu/submission.h"
#include <nuski/app/application.h>
#include <nuski/core/version.h>
#include <nuski/window/window.h>
#include <nuski/ui/ui_context.h>
#ifdef _WIN32
#include "../../src/gpu/win32_pacing.h"
#include "dxgi.h"
#endif

namespace {
using namespace nuski;

struct Scene final : ui::Widget {
    desktop::Cadence cadence;
    void paint(gfx::Painter& p, ui::UiContext& c) override {
        c.fill(p, bounds, {15, 23, 33, 255});
        cadence.draw([&](int x, int y, int w, int h, std::uint32_t color) {
            c.fill(p, {float(x), float(y), float(w), float(h)}, Color::fromRgba8(color));
        });
    }
};

struct Runner {
    app::Application app;
    std::string backend;
    unsigned width{}, height{};
    bool success{};
#ifdef NUSKI_METAL_PROBE
    bool paced{};
#endif

    bool valid(const app::FrameReport& frame, ui::UiContext& ctx) {
        if (!frame.result.ok || !frame.result.usedGpu || !gpu::detail::gpuFrameSubmitted()) return false;
        auto& win = *ctx.window;
        if (backend.empty()) {
            backend = ctx.presenter->backendName();
            width = win.physicalWidth();
            height = win.physicalHeight();
        }
        return win.isExposed() && win.logicalWidth() == probe::width && win.logicalHeight() == probe::height &&
               win.physicalWidth() == width && win.physicalHeight() == height &&
               ctx.presenter->backendName() == backend;
    }

    void advance(app::WindowSession& session, const app::FrameReport& frame) {
#ifdef NUSKI_METAL_PROBE
        const double now = CACurrentMediaTime();
#endif
        auto& time = static_cast<Scene&>(session.root()).cadence;
        if (time.done()) return;
        if (!valid(frame, session.context())) {
            std::cerr << "Nuski requires a stable visible GPU surface and a submission every frame ("
                      << session.context().presenter->backendName() << ")\n";
            app.loop().quit();
            return;
        }
#ifdef NUSKI_METAL_PROBE
        if (!metal::position) return session.requestFrame();
        if (metal::position != time.frame + 1) return app.loop().quit();
        auto& sample = metal::frames[time.frame];
        sample.start = now - (frame.renderUs + frame.presentUs) * 1e-6;
        sample.wait = double(frame.result.drawableWaitNs) * 1e-9;
#endif
        time.tick();
        if (!time.done()) return session.requestFrame();
#ifdef _WIN32
        time.adapterId = gpu::detail::windowAdapterId(*session.context().presenter);
        time.device = desktop::adapterName(time.adapterId);
#endif
        time.report(core::versionString(), backend, int(width), int(height));
        success = true;
        app.loop().addTimer(1250, false, [this] { app.loop().quit(); });
    }

    int run() {
        auto config = app::defaultWindowConfig();
#ifdef NUSKI_METAL_PROBE
        config.lowLatencyMetal = paced;
        gpu::detail::metalProbe.submit = metal::submitted;
#endif
        config.title = "Nuski | Desktop benchmark";
        config.width = probe::width;
        config.height = probe::height;
        config.resizable = config.visible = false;
        auto handle = app.createWindow(std::make_unique<Scene>(), config);
        auto* session = app.session(handle);
        if (!session) {
            std::cerr << app.lastError() << '\n';
            return 1;
        }
        session->onFrame = [this, session](const auto& report) { advance(*session, report); };
        session->show();
        session->context().window->activate();
        app.loop().addTimer(30000, false, [this, handle] {
            if (auto* live = app.session(handle)) {
                std::cerr << "Nuski probe timed out after " << static_cast<Scene&>(live->root()).cadence.frame
                          << " frames. Exposed " << live->context().window->isExposed() << '\n';
                app.loop().quit();
            }
        });
        app.run();
#ifdef NUSKI_METAL_PROBE
        if (success) success = metal::report(paced ? 2u : 3u, core::versionString().data());
#endif
        return success ? 0 : 1;
    }
};
} // namespace

#ifdef NUSKI_METAL_PROBE
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string_view mode = argv[1];
    if (mode != "reference" && mode != "render" && mode != "combined") return 2;
    nuski::gpu::detail::metalProbe.reference = mode == "reference";
    Runner runner;
    runner.paced = mode == "combined";
    return runner.run();
}
#else
int main() { return Runner{}.run(); }
#endif
