// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/app/application.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/layout.h>

// Keep the native entry point reachable in LTO builds. CI takes the headless
// branch to smoke-test the same widget tree without linking the audit library.
int main(int argc, char** argv) {
    using namespace nuski;
    const bool headless = argc == 2 && std::string_view(argv[1]) == "--headless";
    app::Application application;
    auto config = app::defaultWindowConfig();
    config.title = "Nuski Managed Minimal";
    config.width = 640;
    config.height = 360;
    auto root = std::make_unique<ui::FlexBox>(ui::Direction::Column, 8.f, 16.f);
    root->emplace<ui::Label>("Nuski Minimal Probe");
    auto& button = root->emplace<ui::Button>("Close");
    const auto handle = headless ? application.createHeadless(std::move(root), config)
                                 : application.createWindow(std::move(root), config);
    auto* session = application.session(handle);
    if (!session) return 1;
    button.keep(button.clicked.connect([&] { application.close(handle); }));
    bool rendered = false;
    session->onFrame = [&](const app::FrameReport& frame) {
        rendered = frame.result.ok && frame.primitives > 0;
        if (headless) application.close(handle);
    };
    application.run();
    return rendered ? 0 : 1;
}
