// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "settings_store.h"
#include "window_state.h"

#include <nuski/agent/audits.h>
#include <nuski/app/application.h>
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/dsl.h>
#include <nuski/ui/overlays.h>

#include <array>
#include <cstdint>
#include <functional>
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

inline void saveWindowGeometryOnce(
    WindowStateStore& store, std::string_view windowId, app::WindowSession* session,
    const std::shared_ptr<std::shared_ptr<WindowSeedContext>>& seedCtx,
    const std::shared_ptr<bool>& geometrySaved) {
    if (!session || (geometrySaved && *geometrySaved)) return;
    const auto res = saveSessionWindowState(
        store, windowId, session, seedCtx ? (*seedCtx).get() : nullptr);
    if (geometrySaved && res && res->persisted()) *geometrySaved = true;
}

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
        if (allowDiscardClose || (values() == saved && !durabilityPending)) return true;
        if (confirming) return false;
        confirming = true;
        const bool durabilityOnly = (values() == saved) && durabilityPending;
        auto dialog = std::make_unique<ui::ConfirmDialog>(
            durabilityOnly ? "Disk sync pending" : "Discard changes?",
            durabilityOnly ? "Settings changes are awaiting disk sync. Close anyway?"
                           : "Your appearance settings have not been applied.",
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

enum class WindowCloseState : std::uint8_t {
    Closed,
    Open,
    DrainingClose,
    Confirming,
    Saving,
    QuitApproved,
    CloseAuthorized,
};

struct SettingsWindowController : public WeakAnchor {
    using Options = AppearanceOptions;

    static constexpr WindowSizeBounds kWindowBounds{640, 480, 460, 400};
    static constexpr std::string_view kWindowId = "settings";

    SettingsStore* store{};
    WindowStateStore* windowState{};
    app::Application* application{};
    bool headless{};

    ui::ActionRegistry actions;
    Options saved = kDefaultAppearance;
    std::array<ui::ToggleSwitch*, 3> controls{};
    ui::LineEdit* search{};
    ui::Label* status{};
    ui::Label* notice{};
    ui::Label* embeddedSummary{};
    ui::Label* embeddedTips{};
    ui::Label* previewLabel{};
    ui::FlexBox* noticeRow{};
    ui::Button* retrySyncButton{};
    ui::Button* resetButton{};
    ui::Button* applyButton{};
    ui::Button* cancelButton{};
    ui::Button* previewButton{};
    ui::Button* openDocumentButton{};
    ui::Button* quitButton{};

    window::WindowHandle handle{};
    window::WindowHandle preview{};
    std::uint64_t generation{};
    WindowCloseState closeState{WindowCloseState::Closed};
    std::shared_ptr<std::shared_ptr<WindowSeedContext>> activeSeedCtx;
    std::shared_ptr<bool> activeGeometrySaved;
    std::string saveError;
    bool lastSaveFailed{};
    bool modalActive{};
    bool durabilityPending{};
    bool quitApprovalPending{};
    bool discardOnQuit{};
    bool quitFrozen{};
    Options quitApprovedDraft = kDefaultAppearance;

    std::function<void(const Options&)> onAppearanceChanged;
    std::function<void()> onOpenDocument;
    std::function<void()> onRequestQuit;
    std::function<void(bool)> onQuitDecision;
    std::function<void(window::WindowHandle, std::uint64_t)> onRequestSurfaceWindow;
    std::function<void()> onClosed;

    SettingsWindowController(SettingsStore& settingsStore, WindowStateStore& winState,
                             app::Application& app)
        : store(&settingsStore), windowState(&winState), application(&app) {
        syncFromStore();
    }

    void syncFromStore() {
        saved = store->options();
        lastSaveFailed = false;
        saveError.clear();
        durabilityPending = store->hasPendingDurabilitySync();
    }

    [[nodiscard]] bool isOpen() const noexcept {
        return handle && application && application->session(handle) != nullptr &&
               closeState != WindowCloseState::Closed;
    }

    [[nodiscard]] app::WindowSession* session() const noexcept {
        return (handle && application) ? application->session(handle) : nullptr;
    }

    [[nodiscard]] bool matchesSession(window::WindowHandle h, std::uint64_t gen) const noexcept {
        auto* s = (h && application) ? application->session(h) : nullptr;
        return s != nullptr && h == handle && s->context().windowGeneration == gen;
    }

    [[nodiscard]] Options values() const {
        if (!controls[0] || !controls[1] || !controls[2]) return saved;
        return {controls[0]->states.checked,
                controls[1]->states.checked,
                controls[2]->states.checked};
    }

    [[nodiscard]] bool isDirty() const { return isOpen() && values() != saved; }

    [[nodiscard]] bool needsCloseConfirmation() const {
        return isDirty() || durabilityPending;
    }

    [[nodiscard]] bool chromeBlocked() const noexcept {
        return closeState != WindowCloseState::Open || modalActive || quitFrozen;
    }

    void applyOptionsToControls(const Options& options) {
        if (!controls[0] || !controls[1] || !controls[2]) return;
        for (std::size_t i = 0; i < options.size(); ++i) {
            controls[i]->setChecked(options[i]);
        }
    }

    static std::string shortcutLabel(std::string_view key) {
#if defined(__APPLE__)
        return "Cmd+" + std::string(key);
#else
        return "Ctrl+" + std::string(key);
#endif
    }

    void registerActions() {
        actions.registerAction({
            "settings.find", "Search Settings", shortcutLabel("F"), {},
            window::Key::F, ui_detail::kPrimaryModifier, true, false, false,
            [this] { focusSearch(); }});
        actions.registerAction({
            "settings.preview", "Preview", shortcutLabel("P"), {},
            window::Key::P, ui_detail::kPrimaryModifier, true, false, false,
            [this] { showPreview(); }});
        actions.registerAction({
            "settings.apply", "Apply", shortcutLabel("S"), {},
            window::Key::S, ui_detail::kPrimaryModifier, true, false, false,
            [this] { (void)applyChanges(); }});
        actions.registerAction({
            "settings.cancel", "Cancel", shortcutLabel("R"), {},
            window::Key::R, ui_detail::kPrimaryModifier, true, false, false,
            [this] { revertDraft(); }});
        actions.registerAction({
            "window.document", "Document", shortcutLabel("D"), {},
            window::Key::D, ui_detail::kPrimaryModifier, true, false, false,
            [this] {
                if (onOpenDocument) onOpenDocument();
            }});
        actions.registerAction({
            "window.close", "Close Window", shortcutLabel("W"), {},
            window::Key::W, ui_detail::kPrimaryModifier, true, false, false,
            [this] { requestCloseWindow(); }});
        actions.registerAction({
            "app.quit", "Quit", shortcutLabel("Q"), {},
            window::Key::Q, ui_detail::kPrimaryModifier, true, false, false,
            [this] {
                if (onRequestQuit) onRequestQuit();
            }});
    }

    void syncControlsEnabled() {
        const bool editable = !chromeBlocked();
        for (auto* toggle : controls) {
            if (toggle) toggle->states.enabled = editable;
        }
        if (search) search->readOnly = !editable;
        if (retrySyncButton) retrySyncButton->states.enabled = editable;
        if (resetButton) resetButton->states.enabled = editable;
    }

    void syncActions() {
        const bool enabled = !chromeBlocked();
        actions.setEnabled("settings.find", enabled);
        actions.setEnabled("settings.preview", enabled);
        actions.setEnabled("settings.apply", enabled && !store->isReadOnly());
        actions.setEnabled("settings.cancel", enabled);
        actions.setEnabled("window.document", enabled);
        actions.setEnabled("window.close", enabled);
        actions.setEnabled("app.quit", enabled);
        syncControlsEnabled();
    }

    void focusSearch() {
        auto* s = session();
        if (!s || !search || chromeBlocked()) return;
        s->context().focus(search, ui::FocusReason::Keyboard);
        search->select(0, search->text().size());
    }

    void revertDraft() {
        if (chromeBlocked()) return;
        applyOptionsToControls(saved);
        refresh();
    }

    void requestCloseWindow() {
        if (handle && application) (void)application->close(handle);
    }

    [[nodiscard]] std::string durabilityNotice() const {
        const std::string& err = store->durabilityError();
        if (err.empty() || (lastSaveFailed && err == saveError)) {
            return (lastSaveFailed || store->isReadOnly())
                       ? "Directory sync pending"
                       : "Saved, but directory sync is pending";
        }
        return "Directory sync pending: " + err;
    }

    [[nodiscard]] std::string noticeText() const {
        std::string out;
        if (store->isReadOnly()) {
            const std::string& loadErr = store->loadError();
            SettingsApp::appendNoticePart(
                out, loadErr.empty() ? std::string("Settings are read-only")
                                     : "Read-only: " + loadErr);
        }
        if (lastSaveFailed && !saveError.empty() && saveError != store->loadError()) {
            SettingsApp::appendNoticePart(out, saveError);
        }
        if (durabilityPending) {
            SettingsApp::appendNoticePart(out, durabilityNotice());
        }
        return out;
    }

    [[nodiscard]] std::string statusText(bool dirty) const {
        if (store->isReadOnly()) return "Read-only";
        if (lastSaveFailed) {
            return dirty ? "Unsaved changes (last save failed)" : "Settings not saved";
        }
        if (durabilityPending) {
            return dirty ? "Unsaved changes (sync pending)" : "Saved (sync pending)";
        }
        if (dirty) return "Unsaved changes";
        if (store->loadState() == LoadState::Migrated) {
            return "Legacy settings migrated (apply to save)";
        }
        return "All changes applied";
    }

    static std::string previewSummaryText(const Options& options) {
        std::string out = options[0] ? "Live preview: Dark" : "Live preview: Light";
        out += options[1] ? " / Compact" : " / Standard";
        return out;
    }

    void updatePreviewWindows(const Options& options) {
        if (embeddedSummary) embeddedSummary->accessibleName = previewSummaryText(options);
        if (embeddedTips) embeddedTips->visible = options[2];
        if (auto* prev = application->session(preview)) {
            auto& ctx = prev->context();
            ctx.setCompactDesktop(options[1]);
            ctx.setTheme(themeTokens(options[0] ? Theme::Midnight : Theme::Daylight));
            if (previewLabel) previewLabel->visible = options[2];
            prev->requestFrame();
        }
        if (onAppearanceChanged) onAppearanceChanged(options);
    }

    void refresh() {
        if (!status) return;
        const auto options = values();
        const bool dirty = options != saved;
        status->accessibleName = statusText(dirty);
        const auto detailText = noticeText();
        notice->accessibleName = detailText;
        notice->visible = !detailText.empty();
        retrySyncButton->visible = durabilityPending;
        resetButton->visible = store->canReset();
        noticeRow->visible = durabilityPending || store->canReset();
        syncActions();
        if (auto* s = session()) s->requestFrame();
        updatePreviewWindows(options);
    }

    void filter(std::string text) {
        const auto query = ui_detail::lowercase(std::move(text));
        for (auto* toggle : controls) {
            if (!toggle) continue;
            toggle->visible =
                ui_detail::lowercase(toggle->accessibleName).find(query) != std::string::npos;
        }
    }

    void showPreview() {
        if (chromeBlocked()) return;
        if (auto* prev = application->session(preview)) return prev->show();
        auto config = app::defaultWindowConfig();
        config.title = "Appearance preview";
        config.width = 400;
        config.height = 240;
        auto content = ui::dsl::col(
            ui::dsl::label("My workspace", 20).id("preview/title"),
            ui::dsl::label("Tips are enabled", 14, true).id("preview/tips").ref(previewLabel),
            ui::dsl::button("Done").id("preview/close")
                .onClick([this] { application->close(preview); })
        ).id("preview").gap(12).padding(24).build();
        preview = headless ? application->createHeadless(std::move(content), config)
                           : application->createWindow(std::move(content), config);
        if (!preview) return;
        application->session(preview)->context().followSystemTheme = false;
        updatePreviewWindows(values());
    }

    void pushDialog(std::unique_ptr<ui::ModalDialog> dialog) {
        auto* s = session();
        if (!s) {
            modalActive = false;
            return;
        }
        static_cast<ui::OverlayStack&>(s->root()).push(std::move(dialog), s->context());
        s->requestFrame();
    }

    void persistCurrentGeometryOnce() {
        ui_detail::saveWindowGeometryOnce(
            *windowState, kWindowId, session(), activeSeedCtx, activeGeometrySaved);
    }

    void authorizeAndClose() {
        if (!isOpen()) return;
        persistCurrentGeometryOnce();
        closeState = WindowCloseState::CloseAuthorized;
        syncActions();
        (void)application->close(handle);
    }

    void cancelPendingQuit() {
        if (!isOpen()) return;
        quitApprovalPending = false;
        discardOnQuit = false;
        quitFrozen = false;
        closeState = WindowCloseState::Open;
        syncActions();
        if (auto* s = session()) s->requestFrame();
    }

    [[nodiscard]] bool quitStillValid() const {
        if (!isOpen()) return true;
        if (discardOnQuit) return values() == quitApprovedDraft;
        return !needsCloseConfirmation() && values() == quitApprovedDraft;
    }

    void finalizeQuitClose() {
        if (!isOpen()) return;
        if (discardOnQuit) {
            applyOptionsToControls(saved);
            if (onAppearanceChanged) onAppearanceChanged(saved);
        }
        quitApprovalPending = false;
        discardOnQuit = false;
        quitFrozen = false;
        authorizeAndClose();
    }

    bool beginQuitDrain() {
        if (!isOpen()) return false;
        if (chromeBlocked()) return false;
        closeState = WindowCloseState::DrainingClose;
        quitApprovalPending = true;
        discardOnQuit = false;
        quitFrozen = false;
        syncActions();
        return true;
    }

    void evaluateQuitClose() {
        if (!isOpen()) {
            notifyQuitDecision(true);
            return;
        }
        if (!needsCloseConfirmation()) {
            closeState = WindowCloseState::QuitApproved;
            quitFrozen = true;
            quitApprovedDraft = values();
            syncActions();
            notifyQuitDecision(true);
            return;
        }
        showCloseConfirmDialog(true);
    }

    bool onWindowCloseRequested() {
        if (closeState == WindowCloseState::CloseAuthorized) return true;
        if (chromeBlocked()) return false;
        auto* s = session();
        if (!s) return true;
        closeState = WindowCloseState::DrainingClose;
        syncActions();
        const WeakRef<SettingsWindowController> self(*this);
        const auto h = handle;
        const auto gen = s->context().windowGeneration;
        application->loop().post([self, h, gen] {
            self.invoke([h, gen](SettingsWindowController& ctrl) {
                ctrl.finishSingleCloseDrain(h, gen);
            });
        });
        return false;
    }

    void finishSingleCloseDrain(window::WindowHandle h, std::uint64_t gen) {
        if (!matchesSession(h, gen) || closeState != WindowCloseState::DrainingClose) return;
        if (!needsCloseConfirmation()) {
            authorizeAndClose();
            return;
        }
        showCloseConfirmDialog(false);
    }

    enum class CloseChoice { Cancel, Discard, Apply };

    void notifyQuitDecision(bool approved) {
        if (onQuitDecision) onQuitDecision(approved);
    }

    void handleCloseCancel(bool forQuit) {
        closeState = WindowCloseState::Open;
        quitApprovalPending = false;
        quitFrozen = false;
        syncActions();
        if (forQuit) notifyQuitDecision(false);
    }

    void handleCloseDiscard(bool forQuit) {
        if (forQuit) {
            closeState = WindowCloseState::QuitApproved;
            discardOnQuit = true;
            quitFrozen = true;
            quitApprovedDraft = values();
            syncActions();
            notifyQuitDecision(true);
            return;
        }
        durabilityPending = false;
        applyOptionsToControls(saved);
        if (onAppearanceChanged) onAppearanceChanged(saved);
        authorizeAndClose();
    }

    void handleCloseApply(bool forQuit) {
        const SaveResult res = (!isDirty() && durabilityPending)
                                   ? retryDurabilitySyncResult()
                                   : applyChanges();
        if (res.status == SaveStatus::Durable) {
            if (forQuit) {
                closeState = WindowCloseState::QuitApproved;
                quitFrozen = true;
                quitApprovedDraft = values();
                syncActions();
                notifyQuitDecision(true);
            } else {
                authorizeAndClose();
            }
            return;
        }
        handleCloseCancel(forQuit);
    }

    void handleCloseConfirmChoice(CloseChoice choice, bool forQuit) {
        modalActive = false;
        if (choice == CloseChoice::Cancel) return handleCloseCancel(forQuit);
        if (choice == CloseChoice::Discard) return handleCloseDiscard(forQuit);
        handleCloseApply(forQuit);
    }

    void surfaceForQuit() {
        auto* s = session();
        if (!s) return;
        if (onRequestSurfaceWindow) {
            onRequestSurfaceWindow(handle, s->context().windowGeneration);
            return;
        }
        s->show();
        if (auto* w = s->context().window) w->activate();
    }

    void showCloseConfirmDialog(bool forQuit) {
        if (forQuit) surfaceForQuit();
        const bool durabilityOnly = !isDirty() && durabilityPending;
        closeState = WindowCloseState::Confirming;
        modalActive = true;
        syncActions();
        auto dialog = std::make_unique<ui::ModalDialog>("Save appearance changes?");
        dialog->semanticId = "settings/close-confirm";
        dialog->body.emplace<ui::Label>(
            durabilityOnly
                ? "Settings changes are awaiting disk sync. Apply to retry sync or discard before closing?"
                : "Your appearance settings have not been applied.");
        auto choice = std::make_shared<CloseChoice>(CloseChoice::Cancel);
        WeakRef<ui::ModalDialog> weakDialog(*dialog);
        auto& cancelBtn = dialog->buttonBar.emplace<ui::Button>("Cancel", ui::ButtonVariant::Ghost);
        auto& discardBtn =
            dialog->buttonBar.emplace<ui::Button>("Discard", ui::ButtonVariant::Danger);
        auto& applyBtn = dialog->buttonBar.emplace<ui::Button>("Apply", ui::ButtonVariant::Primary);
        cancelBtn.semanticId = "settings/close-cancel";
        discardBtn.semanticId = "settings/close-discard";
        applyBtn.semanticId = "settings/close-apply";
        applyBtn.states.enabled = !store->isReadOnly();
        dialog->initialFocus = WeakRef<ui::Widget>(cancelBtn);
        dialog->keep(cancelBtn.clicked.connect([weakDialog] {
            weakDialog.invoke([](ui::ModalDialog& d) { d.reject(); });
        }));
        dialog->keep(discardBtn.clicked.connect([weakDialog, choice] {
            *choice = CloseChoice::Discard;
            weakDialog.invoke([](ui::ModalDialog& d) { d.accept(); });
        }));
        dialog->keep(applyBtn.clicked.connect([weakDialog, choice] {
            *choice = CloseChoice::Apply;
            weakDialog.invoke([](ui::ModalDialog& d) { d.accept(); });
        }));
        dialog->keep(dialog->finished.connect([this, choice, forQuit](bool accepted) {
            handleCloseConfirmChoice(accepted ? *choice : CloseChoice::Cancel, forQuit);
        }));
        pushDialog(std::move(dialog));
    }

    void reloadFromDisk() {
        store->load();
        syncFromStore();
        applyOptionsToControls(saved);
        refresh();
    }

    void showConflictDialog() {
        if (modalActive) return;
        modalActive = true;
        syncActions();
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
            modalActive = false;
            syncActions();
            if (!accepted) return;
            if (*choice == ui_detail::ConflictAction::Reload) reloadFromDisk();
            else if (*choice == ui_detail::ConflictAction::Overwrite) (void)applyChanges(true);
        }));
        pushDialog(std::move(dialog));
    }

    void showResetDialog() {
        if (!store->canReset() || modalActive) return;
        modalActive = true;
        syncActions();
        auto dialog = std::make_unique<ui::ConfirmDialog>(
            "Reset settings?", "Back up the existing settings file and restore defaults?",
            "Reset", ui::ConfirmationKind::Destructive);
        dialog->semanticId = "settings/reset-confirm";
        dialog->keep(dialog->finished.connect([this](bool confirmed) {
            modalActive = false;
            syncActions();
            if (!confirmed) return;
            performReset();
        }));
        pushDialog(std::move(dialog));
    }

    void performReset() {
        const auto res = store->resetWithBackup();
        durabilityPending = store->hasPendingDurabilitySync();
        if (res.persisted()) {
            saved = store->options();
            lastSaveFailed = false;
            saveError.clear();
            applyOptionsToControls(saved);
        } else {
            lastSaveFailed = true;
            saveError = SettingsApp::saveFailureMessage(res);
        }
        refresh();
    }

    SaveResult applyChanges(bool overwriteConflict = false) {
        const auto draft = values();
        const auto res = store->save(draft, overwriteConflict);
        durabilityPending = store->hasPendingDurabilitySync();
        if (res.persisted()) {
            saved = draft;
            lastSaveFailed = false;
            saveError.clear();
            refresh();
            return res;
        }
        lastSaveFailed = true;
        saveError = SettingsApp::saveFailureMessage(res);
        refresh();
        if (res.status == SaveStatus::ConflictExternalChange) {
            showConflictDialog();
        }
        return res;
    }

    SaveResult retryDurabilitySyncResult() {
        const auto res = store->retryDurabilitySync();
        durabilityPending = store->hasPendingDurabilitySync();
        refresh();
        return res;
    }

    void retrySync() { (void)retryDurabilitySyncResult(); }

    auto option(std::size_t i, std::string label, std::string_view id) {
        return ui::dsl::toggle(std::move(label), saved[i]).id(id).ref(controls[i])
            .onToggle([this](bool) { refresh(); });
    }

    std::unique_ptr<ui::Widget> buildTree() {
        auto root = std::make_unique<ui::OverlayStack>();
        root->semanticId = "settings";
        root->add(ui::dsl::col(
            ui::dsl::row(
                ui::dsl::label("Appearance", 20).id("settings/title").grow(),
                ui::dsl::button("Document").id("settings/open-document").ref(openDocumentButton),
                ui::dsl::button("Quit").id("settings/quit").ref(quitButton)
            ).id("settings/header").gap(8),
            ui::dsl::row(
                ui::dsl::input().id("settings/search").name("Search settings")
                    .placeholder("Search settings").ref(search).grow()
                    .onChange([this](std::string text) { filter(std::move(text)); }),
                ui::dsl::button("Preview").id("settings/preview").ref(previewButton)
            ).id("settings/search-row").gap(8),
            option(0, "Dark theme", "settings/dark"),
            option(1, "Compact controls", "settings/compact"),
            option(2, "Show tips", "settings/tips"),
            ui::dsl::col(
                ui::dsl::label(previewSummaryText(saved), 13).id("settings/embedded-preview-summary")
                    .ref(embeddedSummary),
                ui::dsl::label("Tips are enabled in the document workspace", 12, true)
                    .id("settings/embedded-preview-tips").ref(embeddedTips).visible(saved[2])
            ).id("settings/embedded-preview").gap(4).padding(8),
            ui::dsl::spacer(),
            ui::dsl::label("", 13, true).id("settings/notice").ref(notice).shrink(0)
                .tap([](ui::Label& lbl) { lbl.wordWrap = true; }).visible(false),
            ui::dsl::row(
                ui::dsl::spacer(),
                ui::dsl::button("Retry sync").id("settings/retry-sync").ref(retrySyncButton)
                    .visible(false).onClick([this] { retrySync(); }),
                ui::dsl::button("Reset settings", ui::ButtonVariant::Danger).id("settings/reset")
                    .ref(resetButton).visible(false).onClick([this] { showResetDialog(); })
            ).id("settings/actions").ref(noticeRow).gap(8).visible(false),
            ui::dsl::row(
                ui::dsl::label("All changes applied", 13, true).id("settings/status")
                    .ref(status).grow(),
                ui::dsl::button("Cancel").id("settings/cancel").ref(cancelButton),
                ui::dsl::button("Apply", ui::ButtonVariant::Primary).id("settings/apply")
                    .ref(applyButton)
            ).id("settings/footer").gap(8)
        ).id("settings/body").padding(20).gap(10).build());
        return root;
    }

    void bindActionButtons() {
        actions.bind(*openDocumentButton, "window.document");
        actions.bind(*quitButton, "app.quit");
        actions.bind(*previewButton, "settings.preview");
        actions.bind(*cancelButton, "settings.cancel");
        actions.bind(*applyButton, "settings.apply");
    }

    void resetWidgets() noexcept {
        controls = {};
        search = nullptr;
        status = nullptr;
        notice = nullptr;
        embeddedSummary = nullptr;
        embeddedTips = nullptr;
        previewLabel = nullptr;
        noticeRow = nullptr;
        retrySyncButton = nullptr;
        resetButton = nullptr;
        applyButton = nullptr;
        cancelButton = nullptr;
        previewButton = nullptr;
        openDocumentButton = nullptr;
        quitButton = nullptr;
    }

    void onWindowClosing(app::WindowSession* closingSession,
                         const std::shared_ptr<std::shared_ptr<WindowSeedContext>>& seedCtx,
                         const std::shared_ptr<bool>& geometrySaved,
                         std::uint64_t expectedGen) {
        if (generation != expectedGen) return;
        ui_detail::saveWindowGeometryOnce(
            *windowState, kWindowId, closingSession, seedCtx, geometrySaved);
        activeSeedCtx.reset();
        activeGeometrySaved.reset();
        if (preview) {
            (void)application->close(preview);
            preview = {};
        }
        resetWidgets();
        handle = {};
        generation = 0;
        modalActive = false;
        quitApprovalPending = false;
        discardOnQuit = false;
        quitFrozen = false;
        quitApprovedDraft = saved;
        closeState = WindowCloseState::Closed;
        if (onClosed) onClosed();
    }

    bool open(bool auditMode) {
        headless = auditMode;
        if (auto* existing = session()) {
            existing->show();
            if (existing->context().window) existing->context().window->activate();
            return true;
        }
        store->load();
        syncFromStore();
        registerActions();
        auto config = app::defaultWindowConfig();
        config.title = "Settings";
        const auto savedState = windowState->stateFor(kWindowId);
        const SavedWindowState* savedPtr = savedState ? &*savedState : nullptr;
        handle = createWindowWithSeedFallback(
            config, savedPtr, kWindowBounds,
            [this, auditMode](const window::WindowConfig& cfg) {
                return auditMode ? application->createHeadless(buildTree(), cfg)
                                 : application->createWindow(buildTree(), cfg);
            });
        auto* s = application->session(handle);
        if (!s) {
            resetWidgets();
            return false;
        }
        const std::uint64_t expectedGen = s->context().windowGeneration;
        generation = expectedGen;
        closeState = WindowCloseState::Open;
        modalActive = false;
        quitApprovalPending = false;
        discardOnQuit = false;
        quitFrozen = false;
        quitApprovedDraft = saved;
        bindActionButtons();
        actions.bindShortcuts(s->context(), s->root());
        auto seedCtx = std::make_shared<std::shared_ptr<WindowSeedContext>>();
        auto geometrySaved = std::make_shared<bool>(false);
        activeSeedCtx = seedCtx;
        activeGeometrySaved = geometrySaved;
        s->onCloseRequested = [this] { return onWindowCloseRequested(); };
        s->onClosing = [this, s, seedCtx, geometrySaved, expectedGen] {
            onWindowClosing(s, seedCtx, geometrySaved, expectedGen);
        };
        refresh();
        *seedCtx = fitAndShowWindow(*s, savedPtr, kWindowBounds).seedContext;
        return true;
    }
};

} // namespace nuski::settings
