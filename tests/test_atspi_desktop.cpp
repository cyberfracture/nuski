// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/app/application.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/layout.h>
#include <nuski/ui/text_controls.h>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <utility>

namespace {
using namespace nuski;

void require(bool ok, const std::string& step) {
    if (ok) return;
    std::cerr << "AT-SPI fixture failed at " << step << '\n';
    std::exit(1);
}

void openWindow(app::Application& application, const std::string& title, int& clicks, bool password) {
    auto root = std::make_unique<ui::FlexBox>(ui::Direction::Column);
    root->semanticId = "form";
    root->accessibleName = title;
    auto& button = root->emplace<ui::Button>("Submit");
    button.semanticId = "form/submit";
    button.keep(button.clicked.connect([title, &clicks] {
        std::cout << title << ' ' << ++clicks << std::endl;
    }));
    auto& field = root->emplace<ui::LineEdit>("private value");
    field.semanticId = "form/private";
    field.accessibleName = "private label";
    field.tooltip = "private help";
    field.select(2, 6);
    field.passwordMode = password;
    field.sensitiveData = !password;
    auto& close = root->emplace<ui::Button>("Close");
    close.semanticId = "form/close";

    window::WindowConfig config;
    config.title = title;
    config.visible = false;
    config.renderer = window::RendererPolicy::Software;
    config.width = 320;
    config.height = 180;
    const auto handle = application.createWindow(std::move(root), config);
    auto* session = application.session(handle);
    require(session != nullptr, "createWindow " + application.lastError());
    close.keep(close.clicked.connect([&application, handle] {
        require(application.loop().post([&application, handle] {
            require(application.close(handle), "close window");
        }), "post close");
    }));
    session->onClosing = [title] { std::cout << "closed " << title << std::endl; };

    // Hidden windows skip presentation. Publish through the installed accessibility observer.
    auto& ctx = session->context();
    require(ctx.window->surfaceHandle().kind == window::SurfaceKind::Xcb, "Xcb surface");
    gfx::DrawList list;
    ctx.RenderFrame(session->root(), list, config.width, config.height, ctx.scale);
}
} // namespace

int main() {
    require(std::getenv("NUSKI_PRIVATE_ATSPI") != nullptr, "run via test_atspi_desktop.py");
    int first{}, second{};
    nuski::app::Application application;
    auto font = nuski::gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    require(font && application.setFont(std::move(*font)), "fixture font");
    openWindow(application, "First", first, false);
    openWindow(application, "Second", second, true);
    application.run();
}
