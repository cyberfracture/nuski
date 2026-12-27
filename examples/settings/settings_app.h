// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "settings_store.h"
#include "window_state.h"

#include <nuski/agent/audits.h>
#include <nuski/app/application.h>
#include <nuski/ui/dsl.h>
#include <nuski/ui/overlays.h>

#include <array>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace nuski::settings {

namespace ui_detail {

inline std::string lowercase(std::string text) {
    for (auto& c : text) {
        if (c >= 'A' && c <= 'Z') c = char(c + ('a' - 'A'));
    }
    return text;
}

#if defined(__APPLE__)
inline constexpr auto kPrimaryModifier = window::ModSuper;
#else
inline constexpr auto kPrimaryModifier = window::ModCtrl;
#endif

enum class ConflictAction { None, Reload, Overwrite };

struct ScopedFlag {
    bool& flag;
    explicit ScopedFlag(bool& target) : flag(target) { flag = true; }
    ~ScopedFlag() { flag = false; }
};

} // namespace ui_detail

struct SettingsApp {
    using Options = AppearanceOptions;

    static constexpr WindowSizeBounds kMainWindowBounds{640, 480, 460, 400};
    static constexpr std::string_view kMainWindowId = "settings";

    SettingsStore store;
    WindowStateStore windowState;
    Options saved = kDefaultAppearance;
    std::array<ui::ToggleSwitch*, 3> controls{};
    ui::LineEdit* search{};
    ui::Label* status{};
    ui::Label* notice{};
    ui::Label* previewLabel{};
    ui::FlexBox* noticeRow{};
    ui::Button* retrySyncButton{};
    ui::Button* resetButton{};
    ui::Button* apply{};
    ui::Button* cancel{};
    window::WindowHandle main, preview;
    std::string saveError;
    bool lastSaveFailed{};
    bool confirming{};
    bool allowDiscardClose{};
    bool durabilityPending{};
    bool headless{};
    app::Application application;

    explicit SettingsApp(SettingsStore initialStore)
        : store(std::move(initialStore)),
          windowState(defaultWindowStateStoreFor(store)),
          application() {
        initFromStore();
    }

    SettingsApp(SettingsStore initialStore, EventLoop& borrowedLoop)
        : store(std::move(initialStore)),
          windowState(defaultWindowStateStoreFor(store)),
          application(borrowedLoop) {
        initFromStore();
    }

    SettingsApp(SettingsStore initialStore, WindowStateStore initialWindowState)
        : store(std::move(initialStore)),
          windowState(std::move(initialWindowState)),
          application() {
        initFromStore();
    }

    SettingsApp(SettingsStore initialStore, WindowStateStore initialWindowState,
                EventLoop& borrowedLoop)
        : store(std::move(initialStore)),
          windowState(std::move(initialWindowState)),
          application(borrowedLoop) {
        initFromStore();
    }

    bool setFont(gfx::FontFace font) {
        return application.setFont(std::move(font));
    }

    void initFromStore() {
        store.load();
        windowState.load();
        saved = store.options();
        lastSaveFailed = false;
        saveError.clear();
        durabilityPending = store.hasPendingDurabilitySync();
    }

    [[nodiscard]] Options values() const {
        return {controls[0]->states.checked,
                controls[1]->states.checked,
                controls[2]->states.checked};
    }

    void applyOptionsToControls(const Options& options) {
        for (std::size_t i = 0; i < options.size(); ++i) {
            controls[i]->setChecked(options[i]);
        }
    }

    static void appendNoticePart(std::string& out, std::string_view part) {
        if (part.empty()) return;
        if (!out.empty()) out += " \u2014 ";
        out += part;
    }

    [[nodiscard]] std::string durabilityNotice() const {
        const std::string& err = store.durabilityError();
        if (err.empty() || (lastSaveFailed && err == saveError)) {
            return (lastSaveFailed || store.isReadOnly())
                       ? "Directory sync pending"
                       : "Saved, but directory sync is pending";
        }
        return "Directory sync pending: " + err;
    }

    [[nodiscard]] std::string noticeText() const {
        std::string out;
        if (store.isReadOnly()) {
            const std::string& loadErr = store.loadError();
            appendNoticePart(out, loadErr.empty() ? std::string("Settings are read-only")
                                                  : "Read-only: " + loadErr);
        }
        if (lastSaveFailed && !saveError.empty() && saveError != store.loadError()) {
            appendNoticePart(out, saveError);
        }
        if (durabilityPending) {
            appendNoticePart(out, durabilityNotice());
        }
        return out;
    }

    [[nodiscard]] std::string statusText(bool dirty) const {
        if (store.isReadOnly()) return "Read-only";
        if (lastSaveFailed) {
            return dirty ? "Unsaved changes (last save failed)" : "Settings not saved";
        }
        if (durabilityPending) {
            return dirty ? "Unsaved changes (sync pending)" : "Saved (sync pending)";
        }
        if (dirty) return "Unsaved changes";
        if (store.loadState() == LoadState::Migrated) {
            return "Legacy settings migrated (apply to save)";
        }
        return "All changes applied";
    }

    void updatePreview(const Options& options) {
        auto* session = application.session(preview);
        if (!session) return;
        auto& ctx = session->context();
        ctx.setCompactDesktop(options[1]);
        ctx.setTheme(themeTokens(options[0] ? Theme::Midnight : Theme::Daylight));
        previewLabel->visible = options[2];
        session->requestFrame();
    }

    void refresh() {
        const auto options = values();
        const bool dirty = options != saved;
        status->accessibleName = statusText(dirty);
        const auto detailText = noticeText();
        notice->accessibleName = detailText;
        notice->visible = !detailText.empty();
        apply->states.enabled = !store.isReadOnly();
        retrySyncButton->visible = durabilityPending;
        resetButton->visible = store.canReset();
        noticeRow->visible = durabilityPending || store.canReset();
        if (auto* session = application.session(main)) session->requestFrame();
        updatePreview(options);
    }

    void filter(std::string text) {
        const auto query = ui_detail::lowercase(std::move(text));
        for (auto* toggle : controls) {
            toggle->visible =
                ui_detail::lowercase(toggle->accessibleName).find(query) != std::string::npos;
        }
    }

    void showPreview() {
        if (auto* session = application.session(preview)) return session->show();
        auto config = app::defaultWindowConfig();
        config.title = "Appearance preview";
        config.width = 400;
        config.height = 240;
        auto content = ui::dsl::col(
            ui::dsl::label("My workspace", 20).id("preview/title"),
            ui::dsl::label("Tips are enabled", 14, true).id("preview/tips").ref(previewLabel),
            ui::dsl::button("Done").id("preview/close")
                .onClick([this] { application.close(preview); })
        ).id("preview").gap(12).padding(24).build();
        preview = headless ? application.createHeadless(std::move(content), config)
                           : application.createWindow(std::move(content), config);
        if (!preview) return;
        application.session(preview)->context().followSystemTheme = false;
        refresh();
    }

    void pushDialog(std::unique_ptr<ui::ModalDialog> dialog) {
        auto* session = application.session(main);
        if (!session) {
            confirming = false;
            return;
        }
        static_cast<ui::OverlayStack&>(session->root()).push(std::move(dialog), session->context());
        session->requestFrame();
    }

    void closeDiscardingDraft() {
        ui_detail::ScopedFlag latch(allowDiscardClose);
        application.close(main);
    }

    bool requestClose() {
        if (allowDiscardClose || values() == saved) return true;
        if (confirming) return false;
        confirming = true;
        auto dialog = std::make_unique<ui::ConfirmDialog>(
            "Discard changes?", "Your appearance settings have not been applied.",
            "Discard", ui::ConfirmationKind::Destructive);
        dialog->semanticId = "settings/discard";
        dialog->keep(dialog->finished.connect([this](bool discard) {
            confirming = false;
            if (!discard) return;
            closeDiscardingDraft();
        }));
        pushDialog(std::move(dialog));
        return false;
    }

    void reloadFromDisk() {
        store.load();
        saved = store.options();
        lastSaveFailed = false;
        saveError.clear();
        durabilityPending = store.hasPendingDurabilitySync();
        applyOptionsToControls(saved);
        refresh();
    }

    void showConflictDialog() {
        if (confirming) return;
        confirming = true;
        auto dialog = std::make_unique<ui::ModalDialog>("Settings changed on disk");
        dialog->semanticId = "settings/conflict";
        dialog->body.emplace<ui::Label>(
            "Another instance updated settings.json. Reload or overwrite?");
        auto choice = std::make_shared<ui_detail::ConflictAction>(ui_detail::ConflictAction::None);
        WeakRef<ui::ModalDialog> weakDialog(*dialog);
        auto& cancelBtn = dialog->buttonBar.emplace<ui::Button>("Cancel", ui::ButtonVariant::Ghost);
        auto& reloadBtn =
            dialog->buttonBar.emplace<ui::Button>("Reload", ui::ButtonVariant::Danger);
        auto& overwriteBtn =
            dialog->buttonBar.emplace<ui::Button>("Overwrite", ui::ButtonVariant::Primary);
        cancelBtn.semanticId = "settings/conflict-cancel";
        reloadBtn.semanticId = "settings/conflict-reload";
        overwriteBtn.semanticId = "settings/conflict-overwrite";
        dialog->initialFocus = WeakRef<ui::Widget>(cancelBtn);
        dialog->keep(cancelBtn.clicked.connect([weakDialog] {
            weakDialog.invoke([](ui::ModalDialog& d) { d.reject(); });
        }));
        dialog->keep(reloadBtn.clicked.connect([weakDialog, choice] {
            *choice = ui_detail::ConflictAction::Reload;
            weakDialog.invoke([](ui::ModalDialog& d) { d.accept(); });
        }));
        dialog->keep(overwriteBtn.clicked.connect([weakDialog, choice] {
            *choice = ui_detail::ConflictAction::Overwrite;
            weakDialog.invoke([](ui::ModalDialog& d) { d.accept(); });
        }));
        dialog->keep(dialog->finished.connect([this, choice](bool accepted) {
            confirming = false;
            if (!accepted) return;
            if (*choice == ui_detail::ConflictAction::Reload) reloadFromDisk();
            else if (*choice == ui_detail::ConflictAction::Overwrite) applyChanges(true);
        }));
        pushDialog(std::move(dialog));
    }

    void showResetDialog() {
        if (!store.canReset() || confirming) return;
        confirming = true;
        auto dialog = std::make_unique<ui::ConfirmDialog>(
            "Reset settings?", "Back up the existing settings file and restore defaults?",
            "Reset", ui::ConfirmationKind::Destructive);
        dialog->semanticId = "settings/reset-confirm";
        dialog->keep(dialog->finished.connect([this](bool confirmed) {
            confirming = false;
            if (!confirmed) return;
            performReset();
        }));
        pushDialog(std::move(dialog));
    }

    void performReset() {
        const auto res = store.resetWithBackup();
        durabilityPending = store.hasPendingDurabilitySync();
        if (res.persisted()) {
            saved = store.options();
            lastSaveFailed = false;
            saveError.clear();
            applyOptionsToControls(saved);
        } else {
            lastSaveFailed = true;
            saveError = saveFailureMessage(res);
        }
        refresh();
    }

    static std::string saveFailureMessage(const SaveResult& result) {
        if (result.status == SaveStatus::LockBusy) {
            return "Settings file is busy; try again";
        }
        return result.error.empty() ? "Could not save settings" : result.error;
    }

    void handleSaveResult(const SaveResult& result, const Options& draft) {
        durabilityPending = store.hasPendingDurabilitySync();
        if (result.persisted()) {
            saved = draft;
            lastSaveFailed = false;
            saveError.clear();
            refresh();
            return;
        }
        lastSaveFailed = true;
        saveError = saveFailureMessage(result);
        refresh();
        if (result.status == SaveStatus::ConflictExternalChange) {
            showConflictDialog();
        }
    }

    void applyChanges(bool overwriteConflict = false) {
        const auto draft = values();
        handleSaveResult(store.save(draft, overwriteConflict), draft);
    }

    void retrySync() {
        (void)store.retryDurabilitySync();
        durabilityPending = store.hasPendingDurabilitySync();
        refresh();
    }

    auto option(std::size_t i, std::string label, std::string_view id) {
        return ui::dsl::toggle(std::move(label), saved[i]).id(id).ref(controls[i])
            .onToggle([this](bool) { refresh(); });
    }

    std::unique_ptr<ui::Widget> build() {
        auto root = std::make_unique<ui::OverlayStack>();
        root->semanticId = "settings";
        root->add(ui::dsl::col(
            ui::dsl::label("Appearance", 22).id("settings/title"),
            ui::dsl::row(
                ui::dsl::input().id("settings/search").name("Search settings")
                    .placeholder("Search settings").ref(search).grow()
                    .onChange([this](std::string text) { filter(std::move(text)); }),
                ui::dsl::button("Preview").id("settings/preview")
                    .onClick([this] { showPreview(); })
            ).gap(10),
            option(0, "Dark theme", "settings/dark"),
            option(1, "Compact controls", "settings/compact"),
            option(2, "Show tips", "settings/tips"),
            ui::dsl::spacer(),
            ui::dsl::label("", 14, true).id("settings/notice").ref(notice).shrink(0)
                .tap([](ui::Label& lbl) { lbl.wordWrap = true; }).visible(false),
            ui::dsl::row(
                ui::dsl::spacer(),
                ui::dsl::button("Retry sync").id("settings/retry-sync").ref(retrySyncButton)
                    .visible(false).onClick([this] { retrySync(); }),
                ui::dsl::button("Reset settings", ui::ButtonVariant::Danger).id("settings/reset")
                    .ref(resetButton).visible(false).onClick([this] { showResetDialog(); })
            ).id("settings/actions").ref(noticeRow).gap(10).visible(false),
            ui::dsl::row(
                ui::dsl::label("All changes applied", 14, true).id("settings/status")
                    .ref(status).grow(),
                ui::dsl::button("Cancel").id("settings/cancel").ref(cancel).onClick([this] {
                    applyOptionsToControls(saved);
                    refresh();
                }),
                ui::dsl::button("Apply", ui::ButtonVariant::Primary).id("settings/apply")
                    .ref(apply).onClick([this] { applyChanges(); })
            ).gap(10)
        ).id("settings/body").padding(24).gap(14).build());
        return root;
    }

    void bindShortcuts(ui::UiContext& ctx) {
        ctx.shortcut(window::Key::F, ui_detail::kPrimaryModifier, [this, &ctx] {
            ctx.focus(search, ui::FocusReason::Keyboard);
            search->select(0, search->text().size());
        });
        ctx.shortcut(window::Key::P, ui_detail::kPrimaryModifier, [this] { showPreview(); });
    }

    window::WindowHandle createMainHandle(bool audit, const window::WindowConfig& config) {
        return audit ? application.createHeadless(build(), config)
                     : application.createWindow(build(), config);
    }

    bool openMain(bool audit) {
        headless = audit;
        auto config = app::defaultWindowConfig();
        config.title = "Settings";
        const auto savedState = windowState.stateFor(kMainWindowId);
        const SavedWindowState* savedPtr = savedState ? &*savedState : nullptr;
        main = createWindowWithSeedFallback(
            config, savedPtr, kMainWindowBounds,
            [this, audit](const window::WindowConfig& cfg) {
                return createMainHandle(audit, cfg);
            });
        auto* session = application.session(main);
        if (!session) return false;
        bindShortcuts(session->context());
        auto seedCtx = std::make_shared<std::shared_ptr<WindowSeedContext>>();
        session->onCloseRequested = [this] { return requestClose(); };
        session->onClosing = [this, session, seedCtx] {
            (void)saveSessionWindowState(windowState, kMainWindowId, session, (*seedCtx).get());
            application.close(preview);
        };
        refresh();
        *seedCtx = fitAndShowWindow(*session, savedPtr, kMainWindowBounds).seedContext;
        return true;
    }

    int run(bool audit) {
        if (!openMain(audit)) return 2;
        if (audit) return check(*application.session(main));
        application.run();
        return 0;
    }

    bool verifyShortcuts(app::WindowSession& session) {
        auto& ctx = session.context();
        auto key = [&](window::Key code) {
            return ctx.dispatch(
                session.root(),
                window::KeyEvent{code, 0, true, false, ui_detail::kPrimaryModifier, {}});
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

    bool showOneDialog(ui::OverlayStack& stack) {
        if (application.close(main) || !confirming) return false;
        auto* first = stack.top();
        return first && !application.close(main) && first == stack.top();
    }

    bool verifyClose(app::WindowSession& session, gfx::DrawList& frame) {
        auto& ctx = session.context();
        auto& stack = static_cast<ui::OverlayStack&>(session.root());
        ctx.focus(search, ui::FocusReason::Keyboard);
        if (!showOneDialog(stack)) return false;
        ctx.RenderFrame(stack, frame, 640, 480);
        ctx.dispatch(stack, window::KeyEvent{window::Key::Escape, 0, true, false, 0, {}});
        if (confirming || ctx.focused() != search) return false;
        if (!showOneDialog(stack)) return false;
        ctx.RenderFrame(stack, frame, 640, 480);
        const auto savedBeforeDiscard = saved;
        static_cast<ui::ConfirmDialog*>(stack.top())->accept();
        application.run();
        return saved == savedBeforeDiscard &&
               !application.session(main) && !application.session(preview);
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

} // namespace nuski::settings
