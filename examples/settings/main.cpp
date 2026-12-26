// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/app/application.h>
#include <nuski/agent/audits.h>
#include <nuski/ui/dsl.h>
#include <nuski/ui/overlays.h>

#include <algorithm>
#include <array>
#include <iostream>

namespace {
using namespace nuski;
using namespace nuski::ui;

std::string lowercase(std::string text) {
    for (auto& c : text)
        if (c >= 'A' && c <= 'Z') c = char(c + ('a' - 'A'));
    return text;
}

#if defined(__APPLE__)
constexpr auto primaryModifier = window::ModSuper;
#else
constexpr auto primaryModifier = window::ModCtrl;
#endif

struct Settings {
    using Options = std::array<bool, 3>;
    Options saved{true, false, true};
    std::array<ToggleSwitch*, 3> controls{};
    LineEdit* search{};
    Label* status{};
    Label* previewLabel{};
    Button* apply{};
    Button* cancel{};
    window::WindowHandle main, preview;
    bool confirming{}, headless{};
    app::Application application;

    Options values() const {
        return {controls[0]->states.checked, controls[1]->states.checked, controls[2]->states.checked};
    }

    void refresh() {
        const auto options = values();
        status->accessibleName = options == saved ? "All changes applied" : "Unsaved changes";
        if (auto* session = application.session(preview)) {
            auto& ctx = session->context();
            ctx.setCompactDesktop(options[1]);
            ctx.setTheme(themeTokens(options[0] ? Theme::Midnight : Theme::Daylight));
            previewLabel->visible = options[2];
            session->requestFrame();
        }
    }

    void filter(std::string text) {
        const auto query = lowercase(std::move(text));
        for (auto* toggle : controls)
            toggle->visible = lowercase(toggle->accessibleName).find(query) != std::string::npos;
    }

    void showPreview() {
        if (auto* session = application.session(preview)) return session->show();
        auto config = app::defaultWindowConfig();
        config.title = "Appearance preview";
        config.width = 400;
        config.height = 240;
        auto content = dsl::col(
            dsl::label("My workspace", 20).id("preview/title"),
            dsl::label("Tips are enabled", 14, true).id("preview/tips").ref(previewLabel),
            dsl::button("Done").id("preview/close").onClick([this] { application.close(preview); })
        ).id("preview").gap(12).padding(24).build();
        preview = headless ? application.createHeadless(std::move(content), config)
                           : application.createWindow(std::move(content), config);
        if (!preview) return;
        application.session(preview)->context().followSystemTheme = false;
        refresh();
    }

    bool requestClose() {
        if (values() == saved) return true;
        if (confirming) return false;
        confirming = true;
        auto dialog = std::make_unique<ConfirmDialog>(
            "Discard changes?", "Your appearance settings have not been applied.", "Discard");
        dialog->semanticId = "settings/discard";
        dialog->keep(dialog->finished.connect([this](bool discard) {
            confirming = false;
            if (!discard) return;
            saved = values();
            application.close(main);
        }));
        auto& session = *application.session(main);
        static_cast<OverlayStack&>(session.root()).push(std::move(dialog), session.context());
        session.requestFrame();
        return false;
    }

    auto option(std::size_t i, std::string label, std::string_view id) {
        return dsl::toggle(std::move(label), saved[i]).id(id).ref(controls[i])
            .onToggle([this](bool) { refresh(); });
    }

    std::unique_ptr<Widget> build() {
        auto root = std::make_unique<OverlayStack>();
        root->semanticId = "settings";
        root->add(dsl::col(
            dsl::label("Appearance", 22).id("settings/title"),
            dsl::row(
                dsl::input().id("settings/search").name("Search settings").placeholder("Search settings")
                    .ref(search).grow().onChange([this](std::string text) { filter(std::move(text)); }),
                dsl::button("Preview").id("settings/preview").onClick([this] { showPreview(); })
            ).gap(10),
            option(0, "Dark theme", "settings/dark"),
            option(1, "Compact controls", "settings/compact"),
            option(2, "Show tips", "settings/tips"),
            dsl::spacer(),
            dsl::row(
                dsl::label("All changes applied", 14, true).id("settings/status").ref(status).grow(),
                dsl::button("Cancel").id("settings/cancel").ref(cancel).onClick([this] {
                    for (std::size_t i = 0; i < saved.size(); ++i) controls[i]->setChecked(saved[i]);
                    refresh();
                }),
                dsl::button("Apply", ButtonVariant::Primary).id("settings/apply").ref(apply).onClick([this] {
                    saved = values();
                    refresh();
                })
            ).gap(10)
        ).id("settings/body").padding(24).gap(14).build());
        return root;
    }

    void bindShortcuts(UiContext& ctx) {
        ctx.shortcut(window::Key::F, primaryModifier, [this, &ctx] {
            ctx.focus(search, FocusReason::Keyboard);
            search->select(0, search->text().size());
        });
        ctx.shortcut(window::Key::P, primaryModifier, [this] { showPreview(); });
    }

    int run(bool audit) {
        headless = audit;
        auto config = app::defaultWindowConfig();
        config.title = "Settings";
        config.minWidth = 460;
        config.minHeight = 400;
        main = audit ? application.createHeadless(build(), config) : application.createWindow(build(), config);
        auto* session = application.session(main);
        if (!session) return 2;
        bindShortcuts(session->context());
        session->onCloseRequested = [this] { return requestClose(); };
        session->onClosing = [this] { application.close(preview); };
        if (audit) return check(*session);
        application.run();
        return 0;
    }

    bool verifyShortcuts(app::WindowSession& session) {
        auto& ctx = session.context();
        auto key = [&](window::Key code) {
            return ctx.dispatch(session.root(), window::KeyEvent{code, 0, true, false, primaryModifier, {}});
        };
        if (!key(window::Key::F) || ctx.focused() != search) return false;
        if (!key(window::Key::P) || !application.session(preview)) return false;
        controls[1]->activate(ctx);
        apply->activate(ctx);
        if (values() != saved) return false;
        controls[0]->activate(ctx);
        cancel->activate(ctx);
        return values() == saved;
    }

    bool showOneDialog(OverlayStack& stack) {
        if (application.close(main) || !confirming) return false;
        auto* first = stack.top();
        return first && !application.close(main) && first == stack.top();
    }

    bool verifyClose(app::WindowSession& session, gfx::DrawList& frame) {
        auto& ctx = session.context();
        auto& stack = static_cast<OverlayStack&>(session.root());
        ctx.focus(search, FocusReason::Keyboard);
        if (!showOneDialog(stack)) return false;
        ctx.RenderFrame(stack, frame, 640, 480);
        ctx.dispatch(stack, window::KeyEvent{window::Key::Escape, 0, true, false, 0, {}});
        if (confirming || ctx.focused() != search) return false;
        if (!showOneDialog(stack)) return false;
        ctx.RenderFrame(stack, frame, 640, 480);
        static_cast<ConfirmDialog*>(stack.top())->accept();
        application.run();
        return !application.session(main) && !application.session(preview);
    }

    int check(app::WindowSession& session) {
        auto& ctx = session.context();
        gfx::DrawList frame;
        ctx.RenderFrame(session.root(), frame, 640, 480);
        auto report = agent::runAudits(session.root(), ctx, frame);
        std::cout << report.toJson().serialize(2) << '\n';
        if (!report.passed) return 1;
        if (!verifyShortcuts(session)) return 1;
        filter("TIPS");
        if (controls[0]->visible || !controls[2]->visible) return 1;
        controls[2]->activate(ctx);
        return verifyClose(session, frame) ? 0 : 1;
    }
};
} // namespace

int main(int argc, char** argv) {
    return Settings{}.run(argc == 2 && std::string_view(argv[1]) == "--headless-audit");
}
