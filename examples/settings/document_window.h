// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "settings_app.h"

#include <nuski/agent/agent_bridge.h>
#include <nuski/core/thread_pool.h>
#include <nuski/core/unicode_norm.h>
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/icons.h>
#include <nuski/ui/text_controls.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nuski::settings {

inline constexpr std::size_t kMaxDocumentBytes = 1024u * 1024u;

enum class DocumentLoadStatus : std::uint8_t {
    Ok,
    Missing,
    Oversized,
    InvalidUtf8,
    SymlinkReadOnly,
    Inaccessible,
};

struct DocumentLoadResult {
    DocumentLoadStatus status = DocumentLoadStatus::Inaccessible;
    std::filesystem::path path;
    std::string text;
    std::string error;

    [[nodiscard]] bool ok() const noexcept { return status == DocumentLoadStatus::Ok; }
};

enum class DocumentSaveStatus : std::uint8_t {
    Durable,
    ReplacedSyncFailed,
    FailedBeforeReplace,
    ReadOnlyBlocked,
};

struct DocumentSaveResult {
    DocumentSaveStatus status = DocumentSaveStatus::FailedBeforeReplace;
    std::filesystem::path path;
    std::string error;
    std::vector<std::filesystem::path> pendingSyncDirs;

    [[nodiscard]] bool durable() const noexcept { return status == DocumentSaveStatus::Durable; }
    [[nodiscard]] bool persisted() const noexcept {
        return status == DocumentSaveStatus::Durable ||
               status == DocumentSaveStatus::ReplacedSyncFailed;
    }
};

namespace doc_detail {

inline DocumentLoadResult mapDocumentReadFailure(const std::filesystem::path& path,
                                                 const detail::FileReadResult& raw) {
    switch (raw.kind) {
    case detail::FileReadKind::Missing:
        return {DocumentLoadStatus::Missing, path, {}, "Document file does not exist"};
    case detail::FileReadKind::Oversized:
        return {DocumentLoadStatus::Oversized, path, {}, "Document exceeds 1 MiB limit"};
    case detail::FileReadKind::SymlinkReadOnly:
        return {DocumentLoadStatus::SymlinkReadOnly, path, {}, "Document file is a symbolic link"};
    case detail::FileReadKind::Inaccessible:
    case detail::FileReadKind::Ok:
        return {DocumentLoadStatus::Inaccessible, path, {},
                raw.error.empty() ? "Document target is not a regular file" : raw.error};
    }
    return {DocumentLoadStatus::Inaccessible, path, {}, "Could not read document"};
}

inline bool validateExistingSaveTarget(std::filesystem::file_type type,
                                       DocumentSaveStatus& status, std::string& error) {
    if (type == std::filesystem::file_type::not_found ||
        type == std::filesystem::file_type::regular) {
        return true;
    }
    status = DocumentSaveStatus::ReadOnlyBlocked;
    error = (type == std::filesystem::file_type::symlink)
                ? "Document target is a symbolic link"
                : "Document target is not a regular file";
    return false;
}

inline bool validateDocumentSaveTarget(const std::filesystem::path& path,
                                       DocumentSaveStatus& status, std::string& error) {
    if (!detail::isValidFsPath(path) || path.parent_path().empty()) {
        status = DocumentSaveStatus::FailedBeforeReplace;
        error = "Invalid document path";
        return false;
    }
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(path, ec);
    if (detail::isNotFoundError(ec)) return true;
    if (ec) {
        status = DocumentSaveStatus::FailedBeforeReplace;
        error = ec.message();
        return false;
    }
    return validateExistingSaveTarget(st.type(), status, error);
}

inline std::filesystem::path utf8ToPath(std::string_view utf8) {
    std::u8string u8;
    u8.reserve(utf8.size());
    for (const char ch : utf8) {
        u8.push_back(static_cast<char8_t>(static_cast<unsigned char>(ch)));
    }
    return std::filesystem::path(u8);
}

inline std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    std::string out;
    out.reserve(u8.size());
    for (const char8_t ch : u8) out.push_back(static_cast<char>(ch));
    return out;
}

inline window::FileDialogOptions makeTextDialogOptions(std::string title,
                                                       const std::optional<std::filesystem::path>& current) {
    window::FileDialogOptions opts;
    opts.title = std::move(title);
    opts.filters = {{"Plain text", {"txt", "md", "log"}}};
    opts.defaultName = "document.txt";
    if (current && !current->empty()) {
        opts.initialDir = pathToUtf8(current->parent_path());
        if (current->has_filename()) opts.defaultName = pathToUtf8(current->filename());
    }
    return opts;
}

inline std::string primaryShortcutHint(std::string_view keys) {
#if defined(__APPLE__)
    return "Cmd+" + std::string(keys);
#else
    return "Ctrl+" + std::string(keys);
#endif
}

enum class LineEnding : std::uint8_t { Lf, CrLf };

inline LineEnding detectLineEnding(std::string_view raw) noexcept {
    bool sawCrLf = false;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\n') {
            if (i == 0 || raw[i - 1] != '\r') return LineEnding::Lf;
            sawCrLf = true;
        }
    }
    return sawCrLf ? LineEnding::CrLf : LineEnding::Lf;
}

inline std::string serializeLineEnding(std::string_view lfText, LineEnding ending) {
    if (ending == LineEnding::Lf) return std::string(lfText);
    std::string out;
    out.reserve(lfText.size() + lfText.size() / 16u);
    for (const char ch : lfText) {
        if (ch == '\n') out.push_back('\r');
        out.push_back(ch);
    }
    return out;
}

inline void appendReportViolations(core::JsonValue::Array& out, const agent::AuditReport& report,
                                   std::string_view windowName) {
    const auto json = report.toJson();
    const auto* obj = json.getIf<core::JsonValue::Object>();
    if (!obj) return;
    const auto it = obj->find("violations");
    if (it == obj->end()) return;
    const auto* list = it->second.getIf<core::JsonValue::Array>();
    if (!list) return;
    for (const auto& entry : *list) {
        if (const auto* item = entry.getIf<core::JsonValue::Object>()) {
            auto copy = *item;
            copy["window"] = std::string(windowName);
            out.emplace_back(std::move(copy));
        } else {
            out.push_back(entry);
        }
    }
}

inline std::optional<DocumentLoadResult> verifyPostReadRegularFile(
    const std::filesystem::path& path) {
    // POSIX readSettingsFileBounded uses atomic O_NOFOLLOW + fstat in settings_store.h.
    // Windows stays strictly pure C++20 stdlib (no native Win32 headers) per repo contract,
    // so recheck symlink_status after reading to narrow any pure-stdlib TOCTOU window.
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(path, ec);
    if (detail::isNotFoundError(ec) ||
        (!ec && st.type() == std::filesystem::file_type::not_found)) {
        return DocumentLoadResult{
            DocumentLoadStatus::Missing, path, {}, "Document file does not exist"};
    }
    if (ec) {
        return DocumentLoadResult{DocumentLoadStatus::Inaccessible, path, {}, ec.message()};
    }
    if (st.type() == std::filesystem::file_type::symlink) {
        return DocumentLoadResult{
            DocumentLoadStatus::SymlinkReadOnly, path, {}, "Document file is a symbolic link"};
    }
    if (st.type() != std::filesystem::file_type::regular) {
        return DocumentLoadResult{
            DocumentLoadStatus::Inaccessible, path, {}, "Document target is not a regular file"};
    }
    return std::nullopt;
}

} // namespace doc_detail

class DocumentStore {
public:
    DocumentStore() = default;
    explicit DocumentStore(DurableIoOps ops) : ops_(std::move(ops)) {}

    [[nodiscard]] static DocumentStore inMemory() {
        DocumentStore store;
        store.inMemory_ = true;
        return store;
    }

    [[nodiscard]] bool isInMemory() const noexcept { return inMemory_; }
    [[nodiscard]] bool hasPendingDurabilitySync() const noexcept { return !pendingSyncDirs_.empty(); }
    [[nodiscard]] const std::vector<std::filesystem::path>& pendingSyncDirs() const noexcept {
        return pendingSyncDirs_;
    }
    [[nodiscard]] const std::string& durabilityError() const noexcept { return durabilityError_; }
    void clearPendingDurabilitySync() noexcept {
        pendingSyncDirs_.clear();
        durabilityError_.clear();
    }
    void recordPendingDurabilitySync(const std::vector<std::filesystem::path>& dirs,
                                     std::string_view err = {}) {
        if (inMemory_) return;
        detail::mergePendingDirs(pendingSyncDirs_, dirs);
        if (durabilityError_.empty() && !err.empty()) durabilityError_ = std::string(err);
    }
    void setIoOps(DurableIoOps ops) { ops_ = std::move(ops); }

    [[nodiscard]] DocumentLoadResult load(const std::filesystem::path& path) const {
        if (inMemory_) return loadInMemory(path);
        if (!detail::isValidFsPath(path)) {
            return {DocumentLoadStatus::Inaccessible, path, {}, "Invalid document path"};
        }
        auto raw = detail::readSettingsFileBounded(path, kMaxDocumentBytes);
        if (raw.kind != detail::FileReadKind::Ok) {
            return doc_detail::mapDocumentReadFailure(path, raw);
        }
        if (auto postErr = doc_detail::verifyPostReadRegularFile(path)) {
            return std::move(*postErr);
        }
        if (!core::isValidUtf8(raw.bytes)) {
            return {DocumentLoadStatus::InvalidUtf8, path, {}, "Document is not valid UTF-8"};
        }
        return {DocumentLoadStatus::Ok, path, std::move(raw.bytes), {}};
    }

    [[nodiscard]] DocumentSaveResult save(const std::filesystem::path& path,
                                          std::string_view text) {
        if (!core::isValidUtf8(text)) {
            return {DocumentSaveStatus::FailedBeforeReplace, path,
                    "Document content is not valid UTF-8", pendingSyncDirs_};
        }
        if (inMemory_) return saveInMemory(path, text);
        DocumentSaveStatus checkStatus = DocumentSaveStatus::FailedBeforeReplace;
        std::string checkErr;
        if (!doc_detail::validateDocumentSaveTarget(path, checkStatus, checkErr)) {
            return {checkStatus, path, std::move(checkErr), pendingSyncDirs_};
        }
        return writeDurableDocument(path, text);
    }

    [[nodiscard]] DocumentSaveResult retryDurabilitySync() {
        if (inMemory_ || pendingSyncDirs_.empty()) {
            durabilityError_.clear();
            return {DocumentSaveStatus::Durable, {}, {}, {}};
        }
        auto retry = retryDirSyncs(pendingSyncDirs_, ops_);
        pendingSyncDirs_ = retry.pendingSyncDirs;
        if (retry.durable()) {
            durabilityError_.clear();
            return {DocumentSaveStatus::Durable, {}, {}, {}};
        }
        durabilityError_ = retry.error;
        return {DocumentSaveStatus::ReplacedSyncFailed, {}, std::move(retry.error), pendingSyncDirs_};
    }

private:
    DocumentLoadResult loadInMemory(const std::filesystem::path& path) const {
        const auto it = memoryFiles_.find(path);
        if (it == memoryFiles_.end()) {
            return {DocumentLoadStatus::Missing, path, {}, "Document does not exist in memory"};
        }
        if (it->second.size() > kMaxDocumentBytes) {
            return {DocumentLoadStatus::Oversized, path, {}, "Document exceeds 1 MiB limit"};
        }
        if (!core::isValidUtf8(it->second)) {
            return {DocumentLoadStatus::InvalidUtf8, path, {}, "Document is not valid UTF-8"};
        }
        return {DocumentLoadStatus::Ok, path, it->second, {}};
    }

    DocumentSaveResult saveInMemory(const std::filesystem::path& path, std::string_view text) {
        if (path.empty()) {
            return {DocumentSaveStatus::FailedBeforeReplace, path, "Invalid document path", {}};
        }
        memoryFiles_[path] = std::string(text);
        pendingSyncDirs_.clear();
        durabilityError_.clear();
        return {DocumentSaveStatus::Durable, path, {}, {}};
    }

    void recordPendingSyncs(const std::vector<std::filesystem::path>& dirs,
                            const std::string& err) {
        if (dirs.empty()) return;
        detail::mergePendingDirs(pendingSyncDirs_, dirs);
        if (durabilityError_.empty() && !err.empty()) durabilityError_ = err;
    }

    void reconcilePendingSyncs(DurableWriteResult& writeRes) {
        const auto priorToRetry =
            detail::filterUnlistedPaths(pendingSyncDirs_, writeRes.pendingSyncDirs);
        if (!priorToRetry.empty()) {
            auto priorRetry = retryDirSyncs(priorToRetry, ops_);
            detail::mergePendingDirs(writeRes.pendingSyncDirs, priorRetry.pendingSyncDirs);
            if (writeRes.error.empty() && !priorRetry.error.empty()) {
                writeRes.error = std::move(priorRetry.error);
            }
        }
        if (!writeRes.pendingSyncDirs.empty()) {
            writeRes.status = DurableWriteStatus::ReplacedSyncFailed;
        }
    }

    DocumentSaveResult writeDurableDocument(const std::filesystem::path& path,
                                            std::string_view text) {
        auto writeRes = writeFileDurable(path, text, ops_);
        if (!writeRes.replaced()) {
            recordPendingSyncs(writeRes.pendingSyncDirs, writeRes.error);
            return {DocumentSaveStatus::FailedBeforeReplace, path,
                    std::move(writeRes.error), pendingSyncDirs_};
        }
        reconcilePendingSyncs(writeRes);
        pendingSyncDirs_ = writeRes.pendingSyncDirs;
        durabilityError_ = writeRes.error;
        const auto status = writeRes.durable() ? DocumentSaveStatus::Durable
                                               : DocumentSaveStatus::ReplacedSyncFailed;
        return {status, path, std::move(writeRes.error), pendingSyncDirs_};
    }

    DurableIoOps ops_;
    std::map<std::filesystem::path, std::string> memoryFiles_;
    std::vector<std::filesystem::path> pendingSyncDirs_;
    std::string durabilityError_;
    bool inMemory_{};
};

enum class PendingDocAction : std::uint8_t {
    None,
    CloseWindow,
    QuitApp,
    NewDocument,
    OpenDocument,
};

class DocumentTextEdit final : public ui::TextEdit {
public:
    using ui::TextEdit::TextEdit;

    std::function<bool()> blockSelectAll;
    std::function<bool()> blockUndo;
    std::function<bool()> blockRedo;
    std::function<void()> onPreeditCleared;

    static bool hasPrimaryModifier(const ui::KeyEvent& e) noexcept {
        const bool altGr = (e.mods & window::ModCtrl) && (e.mods & window::ModAlt);
        return !altGr && (e.mods & (window::ModCtrl | window::ModSuper)) != 0;
    }

    static bool isPrimarySelectAll(const ui::KeyEvent& e) noexcept {
        return hasPrimaryModifier(e) && e.key == window::Key::A &&
               !(e.mods & window::ModShift);
    }

    static bool isPrimaryUndo(const ui::KeyEvent& e) noexcept {
        return hasPrimaryModifier(e) && e.key == window::Key::Z &&
               !(e.mods & window::ModShift);
    }

    static bool isPrimaryY(const ui::KeyEvent& e) noexcept {
        return hasPrimaryModifier(e) && e.key == window::Key::Y;
    }

    static bool isPrimaryRedo(const ui::KeyEvent& e) noexcept {
        return isPrimaryY(e) ||
               (hasPrimaryModifier(e) && e.key == window::Key::Z &&
                (e.mods & window::ModShift));
    }

    static bool matchesBlocked(const std::function<bool()>& guard, bool matches) {
        return matches && guard && guard();
    }

    [[nodiscard]] bool isBlockedKey(const ui::KeyEvent& e) const {
        return matchesBlocked(blockSelectAll, isPrimarySelectAll(e)) ||
               matchesBlocked(blockUndo, isPrimaryUndo(e)) ||
               matchesBlocked(blockRedo, isPrimaryRedo(e));
    }

    bool onKey(const ui::KeyEvent& e, ui::UiContext& c) override {
        if (isBlockedKey(e)) return true;
        const bool hadPreedit = !preedit().empty();
        const bool handled = ui::TextEdit::onKey(e, c);
        if (hadPreedit && preedit().empty() && onPreeditCleared) onPreeditCleared();
        return handled;
    }

    bool onPreedit(const window::ImePreeditEvent& e, ui::UiContext& c) override {
        const bool hadPreedit = !preedit().empty();
        const bool handled = ui::TextEdit::onPreedit(e, c);
        if (hadPreedit && preedit().empty() && onPreeditCleared) onPreeditCleared();
        return handled;
    }

    void onFocus(bool focused) override {
        const bool hadPreedit = !preedit().empty();
        ui::TextEdit::onFocus(focused);
        if (hadPreedit && preedit().empty() && onPreeditCleared) onPreeditCleared();
    }
};

class DocumentRootStack final : public ui::OverlayStack {
public:
    std::function<bool(const ui::KeyEvent&)> onUnhandledKey;

    bool onKey(const ui::KeyEvent& e, ui::UiContext& c) override {
        if (ui::OverlayStack::onKey(e, c)) return true;
        return top() == nullptr && onUnhandledKey && onUnhandledKey(e);
    }
};

struct DocumentWindowController : public WeakAnchor {
    static constexpr WindowSizeBounds kWindowBounds{860, 580, 520, 380};
    static constexpr std::string_view kWindowId = "document";
    static constexpr std::string_view kActivePreeditNotice =
        "Finish or cancel the active input composition before closing";

    using OpenPathChooser = std::function<void(
        const window::FileDialogOptions&,
        std::function<void(std::optional<std::filesystem::path>)>)>;
    using SavePathChooser = std::function<void(
        const window::FileDialogOptions&,
        std::function<void(std::optional<std::filesystem::path>)>)>;
    using SaveWriter = std::function<void(
        const std::filesystem::path&, std::string,
        std::function<void(DocumentSaveResult)>)>;

    DocumentStore* documentStore{};
    WindowStateStore* windowState{};
    ThreadPool* dialogPool{};
    app::Application* application{};
    bool headless{};

    ui::ActionRegistry actions;
    ui::MenuBar* menuBar{};
    ui::ToolBar* toolBar{};
    ui::Label* tipsBanner{};
    ui::FlexBox* noticeBar{};
    ui::Label* noticeLabel{};
    ui::Button* retrySyncButton{};
    DocumentTextEdit* editor{};
    ui::StatusBar* statusBar{};
    WeakRef<ui::TextEdit> activeEditor;

    window::WindowHandle handle{};
    std::uint64_t generation{};
    WindowCloseState closeState{WindowCloseState::Closed};
    AppearanceOptions appearance = kDefaultAppearance;
    std::shared_ptr<std::shared_ptr<WindowSeedContext>> activeSeedCtx;
    std::shared_ptr<bool> activeGeometrySaved;

    std::optional<std::filesystem::path> currentPath;
    doc_detail::LineEnding lineEnding{doc_detail::LineEnding::Lf};
    std::optional<std::string> pristineLoadedBytes;
    std::string savedText;
    std::string openStartText;
    std::string quitApprovedText;
    std::uint64_t editRevision{};
    std::uint64_t savedRevision{};
    std::uint64_t openStartRevision{};
    std::uint64_t quitApprovedRevision{};
    PendingDocAction pendingAction{PendingDocAction::None};
    std::optional<std::filesystem::path> pendingOpenPath;
    bool openDiscardApproved{};
    bool wordWrap{true};
    bool monospace{false};
    bool modalActive{};
    bool dialogPending{};
    bool saveInFlight{};
    bool durabilityPending{};
    bool quitApprovalPending{};
    bool discardOnQuit{};
    bool quitFrozen{};
    std::string noticeError;

    OpenPathChooser openPathChooser;
    SavePathChooser savePathChooser;
    SaveWriter saveWriter;

    std::function<void()> onOpenSettings;
    std::function<void()> onRequestQuit;
    std::function<void(bool)> onQuitDecision;
    std::function<void(window::WindowHandle, std::uint64_t)> onRequestSurfaceWindow;
    std::function<void()> onClosed;

    DocumentWindowController(DocumentStore& docStore, WindowStateStore& winState,
                             ThreadPool& pool, app::Application& app)
        : documentStore(&docStore), windowState(&winState),
          dialogPool(&pool), application(&app) {}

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

    [[nodiscard]] bool isDirty() const noexcept {
        return isOpen() && editor != nullptr && editor->text() != savedText;
    }

    [[nodiscard]] bool hasActivePreedit() const noexcept {
        return isOpen() && editor != nullptr && !editor->preedit().empty();
    }

    [[nodiscard]] bool needsCloseConfirmation() const noexcept {
        return isDirty() || durabilityPending;
    }

    [[nodiscard]] bool actionEnabled(std::string_view id) const noexcept {
        const auto* a = actions.find(id);
        return a != nullptr && a->enabled;
    }

    [[nodiscard]] bool chromeBlocked() const noexcept {
        return closeState != WindowCloseState::Open || modalActive || dialogPending ||
               saveInFlight || quitFrozen;
    }

    [[nodiscard]] bool canEditDocument() const noexcept {
        return isOpen() && !chromeBlocked();
    }

    [[nodiscard]] bool shouldFreezeEditor() const noexcept {
        if (!isOpen()) return true;
        if (quitFrozen) return true;
        if (closeState == WindowCloseState::DrainingClose) return false;
        return !canEditDocument();
    }

    [[nodiscard]] std::string documentDisplayName() const {
        if (!currentPath || currentPath->empty()) return "Untitled";
        const auto name = doc_detail::pathToUtf8(currentPath->filename());
        return name.empty() ? doc_detail::pathToUtf8(*currentPath) : name;
    }

    void registerFileActions() {
        actions.registerAction({
            "file.new", "New", doc_detail::primaryShortcutHint("N"), std::string(ui::icons::plus),
            window::Key::N, ui_detail::kPrimaryModifier, true, false, false,
            [this] { actionNewDocument(); }});
        actions.registerAction({
            "file.open", "Open...", doc_detail::primaryShortcutHint("O"),
            std::string(ui::icons::folder), window::Key::O, ui_detail::kPrimaryModifier,
            true, false, false, [this] { actionOpenDocument(); }});
        actions.registerAction({
            "file.save", "Save", doc_detail::primaryShortcutHint("S"),
            std::string(ui::icons::download), window::Key::S, ui_detail::kPrimaryModifier,
            true, false, false, [this] { actionSave(false); }});
        actions.registerAction({
            "file.saveAs", "Save As...", doc_detail::primaryShortcutHint("Shift+S"),
            std::string(ui::icons::file), window::Key::S,
            static_cast<std::uint8_t>(ui_detail::kPrimaryModifier | window::ModShift),
            true, false, false, [this] { actionSave(true); }});
    }

    void registerEditActions() {
        actions.registerAction({
            "edit.undo", "Undo", doc_detail::primaryShortcutHint("Z"), {},
            window::Key::Z, ui_detail::kPrimaryModifier, false, false, false,
            [this] { actionUndo(); }});
        actions.registerAction({
            "edit.redo", "Redo", doc_detail::primaryShortcutHint("Shift+Z"), {},
            window::Key::Z,
            static_cast<std::uint8_t>(ui_detail::kPrimaryModifier | window::ModShift),
            false, false, false, [this] { actionRedo(); }});
        actions.registerAction({
            "edit.selectAll", "Select All", doc_detail::primaryShortcutHint("A"), {},
            window::Key::A, ui_detail::kPrimaryModifier, true, false, false,
            [this] { actionSelectAll(); }});
    }

    void registerViewAndWindowActions() {
        actions.registerAction({
            "view.wordWrap", "Word Wrap", doc_detail::primaryShortcutHint("Alt+W"), {},
            window::Key::W,
            static_cast<std::uint8_t>(ui_detail::kPrimaryModifier | window::ModAlt),
            true, true, wordWrap, [this] {
                if (const auto* a = actions.find("view.wordWrap")) setWordWrap(a->checked);
            }});
        actions.registerAction({
            "view.monospace", "Monospace", doc_detail::primaryShortcutHint("Alt+M"), {},
            window::Key::M,
            static_cast<std::uint8_t>(ui_detail::kPrimaryModifier | window::ModAlt),
            true, true, monospace, [this] {
                if (const auto* a = actions.find("view.monospace")) setMonospace(a->checked);
            }});
        actions.registerAction({
            "view.commandPalette", "Command Palette", doc_detail::primaryShortcutHint("K"),
            std::string(ui::icons::command), window::Key::K, ui_detail::kPrimaryModifier,
            true, false, false, [this] { openCommandPalette(); }});
        actions.registerAction({
            "window.settings", "Settings", doc_detail::primaryShortcutHint("P"),
            std::string(ui::icons::settings), window::Key::P, ui_detail::kPrimaryModifier,
            true, false, false, [this] {
                if (!chromeBlocked() && onOpenSettings) onOpenSettings();
            }});
        actions.registerAction({
            "window.close", "Close Window", doc_detail::primaryShortcutHint("W"),
            std::string(ui::icons::close), window::Key::W, ui_detail::kPrimaryModifier,
            true, false, false, [this] { requestCloseWindow(); }});
        actions.registerAction({
            "app.quit", "Quit", doc_detail::primaryShortcutHint("Q"), {},
            window::Key::Q, ui_detail::kPrimaryModifier, true, false, false,
            [this] {
                if (!chromeBlocked() && onRequestQuit) onRequestQuit();
            }});
    }

    void registerActions() {
        registerFileActions();
        registerEditActions();
        registerViewAndWindowActions();
    }

    void syncActions() {
        const bool enabled = canEditDocument();
        if (editor) editor->readOnly = shouldFreezeEditor();
        bool canUndo = false;
        bool canRedo = false;
        activeEditor.invoke([&](const ui::TextEdit& ed) {
            canUndo = ed.canUndo();
            canRedo = ed.canRedo();
        });
        actions.setEnabled("file.new", enabled);
        actions.setEnabled("file.open", enabled);
        actions.setEnabled("file.save", enabled);
        actions.setEnabled("file.saveAs", enabled);
        actions.setEnabled("edit.undo", enabled && canUndo);
        actions.setEnabled("edit.redo", enabled && canRedo);
        actions.setEnabled("edit.selectAll", enabled && activeEditor.alive());
        actions.setEnabled("view.wordWrap", enabled);
        actions.setEnabled("view.monospace", enabled);
        actions.setEnabled("view.commandPalette", enabled);
        actions.setEnabled("window.settings", enabled);
        actions.setEnabled("window.close", enabled);
        actions.setEnabled("app.quit", enabled);
        actions.setChecked("view.wordWrap", wordWrap);
        actions.setChecked("view.monospace", monospace);
    }

    [[nodiscard]] std::string statusStateLabel() const {
        if (closeState == WindowCloseState::CloseAuthorized) return "Closing";
        if (saveInFlight || closeState == WindowCloseState::Saving) return "Saving";
        if (durabilityPending) return isDirty() ? "Modified (sync pending)" : "Saved (sync pending)";
        return isDirty() ? "Modified" : "Clean";
    }

    [[nodiscard]] std::string modeLabel() const {
        std::string out = wordWrap ? "Wrap" : "No wrap";
        out += monospace ? " / Mono" : " / Sans";
        return out;
    }

    [[nodiscard]] std::string fullNoticeText() const {
        std::string out = noticeError;
        if (durabilityPending) {
            const std::string& err = documentStore->durabilityError();
            const std::string syncMsg =
                err.empty() ? "Saved, but directory sync is pending"
                            : ("Directory sync pending: " + err);
            SettingsApp::appendNoticePart(out, syncMsg);
        }
        return out;
    }

    void syncStatusAndTitle() {
        auto* s = session();
        const std::string name = documentDisplayName();
        if (s && s->context().window) {
            std::string title = name + (isDirty() ? " *" : "") + " - Nuski Document";
            s->context().window->setTitle(title);
        }
        if (statusBar) {
            statusBar->setSegment("file", name, false);
            statusBar->setSegment("state", statusStateLabel(), false);
            statusBar->setSegment("mode", modeLabel(), true);
            const std::size_t bytes = editor ? editor->text().size() : 0u;
            statusBar->setSegment("length", std::to_string(bytes) + " B", true);
        }
    }

    void syncNoticeBar() {
        if (!noticeBar || !noticeLabel || !retrySyncButton) return;
        const std::string text = fullNoticeText();
        noticeLabel->accessibleName = text;
        retrySyncButton->visible = durabilityPending;
        retrySyncButton->states.enabled = !chromeBlocked();
        noticeBar->visible = !text.empty() || durabilityPending;
    }

    void syncUi() {
        if (!isOpen()) return;
        if (editor && editor->text() != savedText) pristineLoadedBytes.reset();
        if (noticeError == kActivePreeditNotice && !hasActivePreedit()) {
            noticeError.clear();
        }
        syncActions();
        syncStatusAndTitle();
        syncNoticeBar();
        if (auto* s = session()) s->requestFrame();
    }

    void onEditorChanged() {
        ++editRevision;
        pristineLoadedBytes.reset();
        syncUi();
    }

    bool handleChromeRedoKey(const ui::KeyEvent& e) {
        if (!e.pressed || !DocumentTextEdit::isPrimaryY(e)) return false;
        auto* s = session();
        if (!s || s->context().focused() == editor) return false;
        if (canEditDocument() && actionEnabled("edit.redo")) {
            (void)actions.trigger("edit.redo");
        }
        return true;
    }

    void applyAppearance(const AppearanceOptions& options) {
        appearance = options;
        auto* s = session();
        if (!s) return;
        auto& ctx = s->context();
        ctx.followSystemTheme = false;
        ctx.setTheme(themeTokens(options[0] ? Theme::Midnight : Theme::Daylight));
        ctx.setCompactDesktop(options[1]);
        if (tipsBanner) tipsBanner->visible = options[2];
        s->requestFrame();
    }

    void setWordWrap(bool enabled) {
        wordWrap = enabled;
        if (editor) editor->wordWrap = enabled;
        syncUi();
    }

    void setMonospace(bool enabled) {
        monospace = enabled;
        if (editor) editor->monospace = enabled;
        syncUi();
    }

    void actionUndo() {
        if (chromeBlocked()) return;
        activeEditor.invoke([](ui::TextEdit& ed) {
            if (ed.canUndo()) ed.undo();
        });
        syncUi();
    }

    void actionRedo() {
        if (chromeBlocked()) return;
        activeEditor.invoke([](ui::TextEdit& ed) {
            if (ed.canRedo()) ed.redo();
        });
        syncUi();
    }

    void actionSelectAll() {
        if (chromeBlocked()) return;
        activeEditor.invoke([](ui::TextEdit& ed) { ed.select(0, ed.text().size()); });
        syncUi();
    }

    void openCommandPalette() {
        auto* s = session();
        if (!s || chromeBlocked()) return;
        auto& stack = static_cast<ui::OverlayStack&>(s->root());
        if (dynamic_cast<ui::CommandPalette*>(stack.top())) return;
        (void)ui::CommandPalette::open(actions, stack, s->context());
        s->requestFrame();
    }

    void vetoForActivePreedit(bool forQuit = false) {
        noticeError = std::string(kActivePreeditNotice);
        pendingAction = PendingDocAction::None;
        pendingOpenPath.reset();
        openDiscardApproved = false;
        if (forQuit) {
            quitApprovalPending = false;
            discardOnQuit = false;
            quitFrozen = false;
        }
        closeState = WindowCloseState::Open;
        syncUi();
        if (forQuit) notifyQuitDecision(false);
    }

    void resetDocumentContent(std::optional<std::filesystem::path> path, std::string text) {
        if (!editor) return;
        editor->readOnly = false;
        editor->setText(std::move(text));
        savedText = editor->text();
        currentPath = std::move(path);
        savedRevision = editRevision;
        noticeError.clear();
        syncUi();
    }

    void resetToUntitledNew() {
        pendingAction = PendingDocAction::None;
        pendingOpenPath.reset();
        openDiscardApproved = false;
        lineEnding = doc_detail::LineEnding::Lf;
        pristineLoadedBytes.reset();
        documentStore->clearPendingDurabilitySync();
        durabilityPending = false;
        resetDocumentContent(std::nullopt, {});
    }

    void actionNewDocument() {
        if (!canEditDocument()) return;
        if (hasActivePreedit()) {
            vetoForActivePreedit();
            return;
        }
        if (needsCloseConfirmation()) {
            showUnsavedConfirmDialog(PendingDocAction::NewDocument);
            return;
        }
        resetToUntitledNew();
    }

    DocumentLoadResult openDocumentPath(const std::filesystem::path& path) {
        auto res = documentStore->load(path);
        if (!res.ok()) {
            noticeError = res.error.empty() ? "Could not open document" : res.error;
            syncUi();
            return res;
        }
        const std::string rawBytes = res.text;
        lineEnding = doc_detail::detectLineEnding(rawBytes);
        resetDocumentContent(res.path, rawBytes);
        pristineLoadedBytes = rawBytes;
        return res;
    }

    void chooseOpenPath(std::function<void(std::optional<std::filesystem::path>)> done) {
        auto opts = doc_detail::makeTextDialogOptions("Open document", currentPath);
        if (openPathChooser) {
            openPathChooser(opts, std::move(done));
            return;
        }
        if (documentStore->isInMemory() || !dialogPool || !application) {
            done(std::nullopt);
            return;
        }
        const auto h = handle;
        const auto gen = generation;
        (void)window::openFileDialogAsync(
            *dialogPool, application->loop(), WeakRef<DocumentWindowController>(*this),
            std::move(opts),
            [h, gen, done = std::move(done)](DocumentWindowController& self,
                                             std::vector<std::string> paths) mutable {
                if (!self.matchesSession(h, gen)) return;
                if (paths.empty() || paths.front().empty()) {
                    done(std::nullopt);
                } else {
                    done(doc_detail::utf8ToPath(paths.front()));
                }
            });
    }

    void chooseSavePath(std::function<void(std::optional<std::filesystem::path>)> done) {
        auto opts = doc_detail::makeTextDialogOptions("Save document", currentPath);
        if (savePathChooser) {
            savePathChooser(opts, std::move(done));
            return;
        }
        if (documentStore->isInMemory()) {
            done(currentPath.value_or(std::filesystem::path("untitled.txt")));
            return;
        }
        if (!dialogPool || !application) {
            done(std::nullopt);
            return;
        }
        const auto h = handle;
        const auto gen = generation;
        (void)window::saveFileDialogAsync(
            *dialogPool, application->loop(), WeakRef<DocumentWindowController>(*this),
            std::move(opts),
            [h, gen, done = std::move(done)](DocumentWindowController& self,
                                             std::optional<std::string> selected) mutable {
                if (!self.matchesSession(h, gen)) return;
                if (!selected || selected->empty()) {
                    done(std::nullopt);
                } else {
                    done(doc_detail::utf8ToPath(*selected));
                }
            });
    }

    [[nodiscard]] bool editedSinceOpenChooser() const noexcept {
        return editRevision != openStartRevision ||
               (editor != nullptr && editor->text() != openStartText);
    }

    void launchOpenChooser() {
        dialogPending = true;
        openStartRevision = editRevision;
        openStartText = editor ? editor->text() : std::string{};
        syncUi();
        const WeakRef<DocumentWindowController> self(*this);
        const auto h = handle;
        const auto gen = generation;
        chooseOpenPath([self, h, gen](std::optional<std::filesystem::path> chosen) {
            self.invoke([h, gen, chosen = std::move(chosen)](DocumentWindowController& ctrl) {
                ctrl.handleOpenPathChosen(h, gen, std::move(chosen));
            });
        });
    }

    void handleOpenPathChosen(window::WindowHandle h, std::uint64_t gen,
                              std::optional<std::filesystem::path> chosen) {
        if (!matchesSession(h, gen)) return;
        dialogPending = false;
        const bool approvedDiscard = openDiscardApproved;
        openDiscardApproved = false;
        if (!chosen) {
            pendingAction = PendingDocAction::None;
            pendingOpenPath.reset();
            syncUi();
            return;
        }
        if (hasActivePreedit()) {
            vetoForActivePreedit();
            return;
        }
        const bool editedSinceOpen = editedSinceOpenChooser();
        const bool needsConfirm =
            editedSinceOpen || (!approvedDiscard && needsCloseConfirmation());
        if (needsConfirm) {
            pendingOpenPath = std::move(chosen);
            showUnsavedConfirmDialog(PendingDocAction::OpenDocument);
            return;
        }
        pendingAction = PendingDocAction::None;
        pendingOpenPath.reset();
        (void)openDocumentPath(*chosen);
    }

    void completePendingOpenAfterConfirm(bool discarded) {
        pendingAction = PendingDocAction::None;
        if (pendingOpenPath) {
            const auto target = std::move(*pendingOpenPath);
            pendingOpenPath.reset();
            openDiscardApproved = false;
            (void)openDocumentPath(target);
            return;
        }
        openDiscardApproved = discarded;
        launchOpenChooser();
    }

    void actionOpenDocument() {
        if (!canEditDocument()) return;
        if (hasActivePreedit()) {
            vetoForActivePreedit();
            return;
        }
        pendingOpenPath.reset();
        openDiscardApproved = false;
        if (needsCloseConfirmation()) {
            showUnsavedConfirmDialog(PendingDocAction::OpenDocument);
            return;
        }
        launchOpenChooser();
    }

    void actionSave(bool forcePrompt) {
        if (!canEditDocument()) return;
        if (hasActivePreedit()) {
            vetoForActivePreedit();
            return;
        }
        beginSave(forcePrompt, PendingDocAction::None);
    }

    void retrySync() {
        if (!canEditDocument()) return;
        const auto res = documentStore->retryDurabilitySync();
        durabilityPending = documentStore->hasPendingDurabilitySync();
        if (res.durable() && !durabilityPending) noticeError.clear();
        syncUi();
    }

    struct SaveSnapshot {
        window::WindowHandle handle{};
        std::uint64_t generation{};
        std::uint64_t revision{};
        std::string text;
        PendingDocAction action{PendingDocAction::None};
        std::string diskBytes;
    };

    [[nodiscard]] SaveSnapshot captureSaveSnapshot(PendingDocAction action) const {
        return {handle, generation, editRevision,
                editor ? editor->text() : std::string{}, action, {}};
    }

    void notifyQuitDecision(bool approved) {
        if (onQuitDecision) onQuitDecision(approved);
    }

    void abortSaveTransition(PendingDocAction action) {
        saveInFlight = false;
        dialogPending = false;
        pendingAction = PendingDocAction::None;
        pendingOpenPath.reset();
        openDiscardApproved = false;
        if (action == PendingDocAction::CloseWindow || action == PendingDocAction::QuitApp) {
            closeState = WindowCloseState::Open;
            quitApprovalPending = false;
            quitFrozen = false;
        }
        syncUi();
        if (action == PendingDocAction::QuitApp) notifyQuitDecision(false);
    }

    [[nodiscard]] bool editedSinceSnapshot(const SaveSnapshot& snap) const noexcept {
        if (editRevision != snap.revision || hasActivePreedit()) return true;
        return !editor || editor->text() != snap.text;
    }

    void recordQuitApproval(bool discard) {
        pendingAction = PendingDocAction::None;
        closeState = WindowCloseState::QuitApproved;
        discardOnQuit = discard;
        quitFrozen = true;
        quitApprovedRevision = editRevision;
        quitApprovedText = editor ? editor->text() : std::string{};
        syncUi();
        notifyQuitDecision(true);
    }

    void finishCleanSave(const SaveSnapshot& snap) {
        pendingAction = PendingDocAction::None;
        if (snap.action == PendingDocAction::QuitApp) {
            recordQuitApproval(false);
            return;
        }
        if (snap.action == PendingDocAction::CloseWindow) {
            authorizeAndClose();
            return;
        }
        if (snap.action == PendingDocAction::NewDocument) {
            resetToUntitledNew();
            return;
        }
        if (snap.action == PendingDocAction::OpenDocument) {
            completePendingOpenAfterConfirm(false);
            return;
        }
        syncUi();
    }

    void importSaveDurabilityState(const std::filesystem::path& path,
                                   const DocumentSaveResult& res) {
        if (res.durable()) {
            documentStore->clearPendingDurabilitySync();
            durabilityPending = false;
            return;
        }
        if (!res.pendingSyncDirs.empty()) {
            documentStore->recordPendingDurabilitySync(res.pendingSyncDirs, res.error);
        } else if (res.status == DocumentSaveStatus::ReplacedSyncFailed &&
                   !path.parent_path().empty()) {
            documentStore->recordPendingDurabilitySync({path.parent_path()}, res.error);
        }
        durabilityPending = documentStore->hasPendingDurabilitySync() ||
                            res.status == DocumentSaveStatus::ReplacedSyncFailed;
    }

    void handleSaveCompleted(const SaveSnapshot& snap, const std::filesystem::path& path,
                             const DocumentSaveResult& res) {
        if (!matchesSession(snap.handle, snap.generation)) return;
        saveInFlight = false;
        importSaveDurabilityState(path, res);
        if (!res.persisted()) {
            noticeError = res.error.empty() ? "Could not save document" : res.error;
            abortSaveTransition(snap.action);
            return;
        }
        savedText = snap.text;
        savedRevision = snap.revision;
        currentPath = path;
        noticeError.clear();
        if (editedSinceSnapshot(snap)) {
            pristineLoadedBytes.reset();
            noticeError = "Document changed during save; newer edits remain unsaved";
            abortSaveTransition(snap.action);
            return;
        }
        pristineLoadedBytes = snap.diskBytes;
        if (snap.action != PendingDocAction::None && (!res.durable() || durabilityPending)) {
            abortSaveTransition(snap.action);
            return;
        }
        finishCleanSave(snap);
    }

    void executeSave(SaveSnapshot snap, const std::filesystem::path& path) {
        const bool usePristine =
            pristineLoadedBytes.has_value() && snap.text == savedText &&
            snap.revision == savedRevision;
        const std::string diskText =
            usePristine ? *pristineLoadedBytes
                        : doc_detail::serializeLineEnding(snap.text, lineEnding);
        snap.diskBytes = diskText;
        const WeakRef<DocumentWindowController> self(*this);
        auto finish = [self, snap, path](DocumentSaveResult res) {
            self.invoke([&snap, &path, &res](DocumentWindowController& ctrl) {
                ctrl.handleSaveCompleted(snap, path, res);
            });
        };
        if (saveWriter) {
            saveWriter(path, diskText, std::move(finish));
            return;
        }
        finish(documentStore->save(path, diskText));
    }

    void handleSavePathChosen(window::WindowHandle h, std::uint64_t gen,
                              PendingDocAction action, std::uint64_t startRevision,
                              std::string_view startText,
                              std::optional<std::filesystem::path> chosen) {
        if (!matchesSession(h, gen)) return;
        dialogPending = false;
        if (!chosen) {
            abortSaveTransition(action);
            return;
        }
        if (!editor || editRevision != startRevision || editor->text() != startText ||
            hasActivePreedit()) {
            noticeError = "Document changed while choosing a file path; newer edits remain unsaved";
            abortSaveTransition(action);
            return;
        }
        executeSave(captureSaveSnapshot(action), *chosen);
    }

    void beginSave(bool forcePrompt, PendingDocAction action) {
        if (!editor) return;
        if (hasActivePreedit()) {
            vetoForActivePreedit(action == PendingDocAction::QuitApp);
            return;
        }
        if (forcePrompt || !currentPath.has_value()) {
            const std::uint64_t startRevision = editRevision;
            std::string startText = editor->text();
            dialogPending = true;
            saveInFlight = true;
            syncUi();
            const WeakRef<DocumentWindowController> self(*this);
            const auto h = handle;
            const auto gen = generation;
            chooseSavePath([self, h, gen, action, startRevision,
                            startText = std::move(startText)](
                               std::optional<std::filesystem::path> chosen) mutable {
                self.invoke([h, gen, action, startRevision,
                             startText = std::move(startText),
                             chosen = std::move(chosen)](
                                DocumentWindowController& ctrl) mutable {
                    ctrl.handleSavePathChosen(h, gen, action, startRevision, startText,
                                              std::move(chosen));
                });
            });
            return;
        }
        saveInFlight = true;
        syncUi();
        executeSave(captureSaveSnapshot(action), *currentPath);
    }

    void requestCloseWindow() {
        if (handle && application) (void)application->close(handle);
    }

    void persistCurrentGeometryOnce() {
        ui_detail::saveWindowGeometryOnce(
            *windowState, kWindowId, session(), activeSeedCtx, activeGeometrySaved);
    }

    void authorizeAndClose() {
        if (!isOpen()) return;
        persistCurrentGeometryOnce();
        closeState = WindowCloseState::CloseAuthorized;
        pendingAction = PendingDocAction::None;
        if (editor) editor->readOnly = true;
        syncUi();
        (void)application->close(handle);
    }

    bool beginQuitDrain() {
        if (!isOpen()) return false;
        if (chromeBlocked()) return false;
        closeState = WindowCloseState::DrainingClose;
        quitApprovalPending = true;
        discardOnQuit = false;
        quitFrozen = false;
        syncUi();
        return true;
    }

    void evaluateQuitClose() {
        if (!isOpen()) {
            notifyQuitDecision(true);
            return;
        }
        if (hasActivePreedit()) {
            vetoForActivePreedit(true);
            return;
        }
        if (!needsCloseConfirmation()) {
            recordQuitApproval(false);
            return;
        }
        showUnsavedConfirmDialog(PendingDocAction::QuitApp);
    }

    [[nodiscard]] bool quitStillValid() const noexcept {
        if (!isOpen()) return true;
        if (!editor || hasActivePreedit()) return false;
        if (editRevision != quitApprovedRevision || editor->text() != quitApprovedText) {
            return false;
        }
        return discardOnQuit || !needsCloseConfirmation();
    }

    void cancelPendingQuit() {
        if (!isOpen()) return;
        quitApprovalPending = false;
        discardOnQuit = false;
        quitFrozen = false;
        pendingAction = PendingDocAction::None;
        closeState = WindowCloseState::Open;
        syncUi();
    }

    void finalizeQuitClose() {
        if (!isOpen()) return;
        if (discardOnQuit) {
            documentStore->clearPendingDurabilitySync();
            durabilityPending = false;
        }
        quitApprovalPending = false;
        discardOnQuit = false;
        quitFrozen = false;
        authorizeAndClose();
    }

    bool onWindowCloseRequested() {
        if (closeState == WindowCloseState::CloseAuthorized) return true;
        if (chromeBlocked()) return false;
        auto* s = session();
        if (!s) return true;
        closeState = WindowCloseState::DrainingClose;
        syncUi();
        const WeakRef<DocumentWindowController> self(*this);
        const auto h = handle;
        const auto gen = s->context().windowGeneration;
        application->loop().post([self, h, gen] {
            self.invoke([h, gen](DocumentWindowController& ctrl) {
                ctrl.finishSingleCloseDrain(h, gen);
            });
        });
        return false;
    }

    void finishSingleCloseDrain(window::WindowHandle h, std::uint64_t gen) {
        if (!matchesSession(h, gen) || closeState != WindowCloseState::DrainingClose) return;
        if (hasActivePreedit()) {
            vetoForActivePreedit(false);
            return;
        }
        if (!needsCloseConfirmation()) {
            authorizeAndClose();
            return;
        }
        showUnsavedConfirmDialog(PendingDocAction::CloseWindow);
    }

    enum class CloseChoice { Cancel, Discard, Save };

    static std::string confirmDialogBody(PendingDocAction action, bool durabilityOnly) {
        if (durabilityOnly) {
            return "The last save has not finished syncing to disk. "
                   "Save to retry sync or discard before continuing?";
        }
        if (action == PendingDocAction::NewDocument) {
            return "Your document has unsaved edits. Save or discard before creating a new document?";
        }
        if (action == PendingDocAction::OpenDocument) {
            return "Your document has unsaved edits. Save or discard before opening another file?";
        }
        return "Your document has unsaved edits. Save or discard before closing?";
    }

    void handleConfirmCancel(PendingDocAction action) {
        pendingAction = PendingDocAction::None;
        pendingOpenPath.reset();
        openDiscardApproved = false;
        if (action == PendingDocAction::QuitApp) {
            notifyQuitDecision(false);
            return;
        }
        if (action == PendingDocAction::CloseWindow) closeState = WindowCloseState::Open;
        syncUi();
    }

    void handleConfirmDiscard(PendingDocAction action) {
        if (action == PendingDocAction::QuitApp) {
            recordQuitApproval(true);
            return;
        }
        documentStore->clearPendingDurabilitySync();
        durabilityPending = false;
        if (action == PendingDocAction::NewDocument) {
            resetToUntitledNew();
            return;
        }
        if (action == PendingDocAction::OpenDocument) {
            completePendingOpenAfterConfirm(true);
            return;
        }
        authorizeAndClose();
    }

    void retryDurabilityForPendingAction(PendingDocAction action) {
        const SaveSnapshot snap = captureSaveSnapshot(action);
        const auto res = documentStore->retryDurabilitySync();
        if (!matchesSession(snap.handle, snap.generation)) return;
        durabilityPending = documentStore->hasPendingDurabilitySync() ||
                            res.status == DocumentSaveStatus::ReplacedSyncFailed;
        if (editedSinceSnapshot(snap)) {
            noticeError = "Document changed during durability sync; newer edits remain unsaved";
            abortSaveTransition(action);
            return;
        }
        if (res.durable() && !durabilityPending) {
            noticeError.clear();
            finishCleanSave(snap);
            return;
        }
        noticeError = res.error.empty() ? "Could not finish syncing document to disk" : res.error;
        abortSaveTransition(action);
    }

    void handleConfirmSave(PendingDocAction action) {
        if (action == PendingDocAction::CloseWindow || action == PendingDocAction::QuitApp) {
            closeState = WindowCloseState::Saving;
        }
        syncUi();
        if (!isDirty() && durabilityPending) {
            retryDurabilityForPendingAction(action);
            return;
        }
        beginSave(false, action);
    }

    void handleUnsavedConfirmChoice(CloseChoice choice, PendingDocAction action) {
        modalActive = false;
        if (choice == CloseChoice::Cancel) return handleConfirmCancel(action);
        if (choice == CloseChoice::Discard) return handleConfirmDiscard(action);
        handleConfirmSave(action);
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

    void showUnsavedConfirmDialog(PendingDocAction action) {
        auto* s = session();
        if (!s) return;
        if (action == PendingDocAction::QuitApp) surfaceForQuit();
        const bool durabilityOnly = !isDirty() && durabilityPending;
        pendingAction = action;
        if (action == PendingDocAction::CloseWindow || action == PendingDocAction::QuitApp) {
            closeState = WindowCloseState::Confirming;
        }
        modalActive = true;
        syncUi();
        auto dialog = std::make_unique<ui::ModalDialog>("Save document changes?");
        dialog->semanticId = "document/close-confirm";
        dialog->body.emplace<ui::Label>(confirmDialogBody(action, durabilityOnly));
        auto choice = std::make_shared<CloseChoice>(CloseChoice::Cancel);
        WeakRef<ui::ModalDialog> weakDialog(*dialog);
        auto& cancelBtn = dialog->buttonBar.emplace<ui::Button>("Cancel", ui::ButtonVariant::Ghost);
        auto& discardBtn =
            dialog->buttonBar.emplace<ui::Button>("Discard", ui::ButtonVariant::Danger);
        auto& saveBtn = dialog->buttonBar.emplace<ui::Button>("Save", ui::ButtonVariant::Primary);
        cancelBtn.semanticId = "document/close-cancel";
        discardBtn.semanticId = "document/close-discard";
        saveBtn.semanticId = "document/close-save";
        dialog->initialFocus = WeakRef<ui::Widget>(cancelBtn);
        dialog->keep(cancelBtn.clicked.connect([weakDialog] {
            weakDialog.invoke([](ui::ModalDialog& d) { d.reject(); });
        }));
        dialog->keep(discardBtn.clicked.connect([weakDialog, choice] {
            *choice = CloseChoice::Discard;
            weakDialog.invoke([](ui::ModalDialog& d) { d.accept(); });
        }));
        dialog->keep(saveBtn.clicked.connect([weakDialog, choice] {
            *choice = CloseChoice::Save;
            weakDialog.invoke([](ui::ModalDialog& d) { d.accept(); });
        }));
        dialog->keep(dialog->finished.connect([this, choice, action](bool accepted) {
            handleUnsavedConfirmChoice(accepted ? *choice : CloseChoice::Cancel, action);
        }));
        static_cast<ui::OverlayStack&>(s->root()).push(std::move(dialog), s->context());
        s->requestFrame();
    }

    void populateChrome(ui::FlexBox& body) {
        auto& menubar = body.emplace<ui::MenuBar>(&actions);
        menubar.semanticId = "document/menubar";
        menubar.addMenu("file", "File",
                        {"file.new", "file.open", "file.save", "file.saveAs", "",
                         "window.close", "app.quit"});
        menubar.addMenu("edit", "Edit", {"edit.undo", "edit.redo", "", "edit.selectAll"});
        menubar.addMenu("view", "View",
                        {"view.wordWrap", "view.monospace", "",
                         "view.commandPalette", "window.settings"});
        menuBar = &menubar;

        auto& toolbar = body.emplace<ui::ToolBar>(&actions);
        toolbar.semanticId = "document/toolbar";
        toolbar.addAction("file.new");
        toolbar.addAction("file.open");
        toolbar.addAction("file.save");
        toolbar.addSeparator();
        toolbar.addAction("edit.undo");
        toolbar.addAction("edit.redo");
        toolbar.addSeparator();
        toolbar.addAction("view.wordWrap");
        toolbar.addAction("view.commandPalette");
        toolbar.addAction("window.settings");
        toolBar = &toolbar;
    }

    void populateContent(ui::FlexBox& body) {
        auto& content = body.emplace<ui::FlexBox>(ui::Direction::Column, 8.f, 12.f);
        content.semanticId = "document/content";
        content.flexGrow = 1.f;

        auto& tips = content.emplace<ui::Label>(
            "Tip: Use " + doc_detail::primaryShortcutHint("K") +
                " for Command Palette or " + doc_detail::primaryShortcutHint("P") +
                " for Settings.",
            13.f, true);
        tips.semanticId = "document/tips";
        tips.wordWrap = true;
        tips.flexShrink = 0.f;
        tips.visible = appearance[2];
        tipsBanner = &tips;

        auto& nBar = content.emplace<ui::FlexBox>(ui::Direction::Row, 8.f, 0.f);
        nBar.semanticId = "document/notice-bar";
        nBar.align = ui::Align::Center;
        nBar.visible = false;
        noticeBar = &nBar;

        auto& nLabel = nBar.emplace<ui::Label>("", 13.f, true);
        nLabel.semanticId = "document/notice";
        nLabel.wordWrap = true;
        nLabel.flexGrow = 1.f;
        noticeLabel = &nLabel;

        auto& retryBtn = nBar.emplace<ui::Button>("Retry sync", ui::ButtonVariant::Tonal);
        retryBtn.semanticId = "document/retry-sync";
        retryBtn.visible = false;
        retryBtn.keep(retryBtn.clicked.connect([this] { retrySync(); }));
        retrySyncButton = &retryBtn;

        auto& ed = content.emplace<DocumentTextEdit>();
        ed.semanticId = "document/editor";
        ed.accessibleName = "Document editor";
        ed.placeholder = "Start writing...";
        ed.wordWrap = wordWrap;
        ed.monospace = monospace;
        ed.flexGrow = 1.f;
        ed.minSize = {240.f, 180.f};
        ed.blockSelectAll = [this] {
            return shouldFreezeEditor() || !actionEnabled("edit.selectAll");
        };
        ed.blockUndo = [this] { return chromeBlocked() || !actionEnabled("edit.undo"); };
        ed.blockRedo = [this] { return chromeBlocked() || !actionEnabled("edit.redo"); };
        ed.onPreeditCleared = [this] { syncUi(); };
        ed.keep(ed.changed.connect([this](const std::string&) {
            onEditorChanged();
        }));
        editor = &ed;
        activeEditor = WeakRef<ui::TextEdit>(ed);
    }

    std::unique_ptr<ui::Widget> buildTree() {
        auto root = std::make_unique<DocumentRootStack>();
        root->semanticId = "document";
        root->onUnhandledKey = [this](const ui::KeyEvent& e) {
            return handleChromeRedoKey(e);
        };
        auto& body = root->emplace<ui::FlexBox>(ui::Direction::Column, 0.f, 0.f);
        body.semanticId = "document/body";
        populateChrome(body);
        populateContent(body);
        auto& status = body.emplace<ui::StatusBar>();
        status.semanticId = "document/statusbar";
        statusBar = &status;
        return root;
    }

    void resetWidgets() noexcept {
        menuBar = nullptr;
        toolBar = nullptr;
        tipsBanner = nullptr;
        noticeBar = nullptr;
        noticeLabel = nullptr;
        retrySyncButton = nullptr;
        editor = nullptr;
        statusBar = nullptr;
        activeEditor = {};
    }

    void resetSessionState() noexcept {
        currentPath.reset();
        lineEnding = doc_detail::LineEnding::Lf;
        pristineLoadedBytes.reset();
        savedText.clear();
        openStartText.clear();
        quitApprovedText.clear();
        editRevision = 0;
        savedRevision = 0;
        openStartRevision = 0;
        quitApprovedRevision = 0;
        pendingAction = PendingDocAction::None;
        pendingOpenPath.reset();
        openDiscardApproved = false;
        noticeError.clear();
        modalActive = false;
        dialogPending = false;
        saveInFlight = false;
        quitApprovalPending = false;
        discardOnQuit = false;
        quitFrozen = false;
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
        resetWidgets();
        handle = {};
        generation = 0;
        resetSessionState();
        closeState = WindowCloseState::Closed;
        if (onClosed) onClosed();
    }

    bool open(bool auditMode, const AppearanceOptions& initialAppearance) {
        headless = auditMode;
        appearance = initialAppearance;
        if (auto* existing = session()) {
            existing->show();
            if (existing->context().window) existing->context().window->activate();
            return true;
        }
        resetSessionState();
        registerActions();
        auto config = app::defaultWindowConfig();
        config.title = "Untitled - Nuski Document";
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
        documentStore->clearPendingDurabilitySync();
        durabilityPending = false;
        actions.bindShortcuts(s->context(), s->root());
        auto seedCtx = std::make_shared<std::shared_ptr<WindowSeedContext>>();
        auto geometrySaved = std::make_shared<bool>(false);
        activeSeedCtx = seedCtx;
        activeGeometrySaved = geometrySaved;
        s->onCloseRequested = [this] { return onWindowCloseRequested(); };
        s->onClosing = [this, s, seedCtx, geometrySaved, expectedGen] {
            onWindowClosing(s, seedCtx, geometrySaved, expectedGen);
        };
        applyAppearance(appearance);
        syncUi();
        s->context().focus(editor, ui::FocusReason::Programmatic);
        *seedCtx = fitAndShowWindow(*s, savedPtr, kWindowBounds).seedContext;
        return true;
    }
};

struct WorkspaceApp : public WeakAnchor {
    enum class QuitTarget : std::uint8_t { Document, Settings };

    SettingsStore settingsStore;
    WindowStateStore windowState;
    DocumentStore documentStore;
    ThreadPool dialogPool{1};
    bool headless{};
    bool quitInProgress{};
    window::WindowHandle quitSourceHandle{};
    std::vector<QuitTarget> quitQueue;
    std::size_t quitIndex{};
    std::unique_ptr<DocumentWindowController> document;
    std::unique_ptr<SettingsWindowController> settings;
    // Application MUST remain the last member so ~Application() runs first
    // while stores, controllers, and dialogPool are still alive.
    app::Application application;

    explicit WorkspaceApp(SettingsStore initialSettings)
        : settingsStore(std::move(initialSettings)),
          windowState(defaultWindowStateStoreFor(settingsStore)),
          documentStore(settingsStore.isInMemory() ? DocumentStore::inMemory() : DocumentStore()),
          application() {
        initControllers();
    }

    WorkspaceApp(SettingsStore initialSettings, EventLoop& borrowedLoop)
        : settingsStore(std::move(initialSettings)),
          windowState(defaultWindowStateStoreFor(settingsStore)),
          documentStore(settingsStore.isInMemory() ? DocumentStore::inMemory() : DocumentStore()),
          application(borrowedLoop) {
        initControllers();
    }

    WorkspaceApp(SettingsStore initialSettings, WindowStateStore initialWindowState,
                 DocumentStore initialDocument = DocumentStore())
        : settingsStore(std::move(initialSettings)),
          windowState(std::move(initialWindowState)),
          documentStore(std::move(initialDocument)),
          application() {
        initControllers();
    }

    WorkspaceApp(SettingsStore initialSettings, WindowStateStore initialWindowState,
                 DocumentStore initialDocument, EventLoop& borrowedLoop)
        : settingsStore(std::move(initialSettings)),
          windowState(std::move(initialWindowState)),
          documentStore(std::move(initialDocument)),
          application(borrowedLoop) {
        initControllers();
    }

    bool setFont(gfx::FontFace font) { return application.setFont(std::move(font)); }

    [[nodiscard]] AppearanceOptions currentAppearance() const {
        if (settings && settings->isOpen()) return settings->values();
        return settingsStore.options();
    }

    void initControllers() {
        settingsStore.load();
        windowState.load();
        document = std::make_unique<DocumentWindowController>(
            documentStore, windowState, dialogPool, application);
        settings = std::make_unique<SettingsWindowController>(
            settingsStore, windowState, application);
        document->onOpenSettings = [this] { (void)openSettings(headless); };
        document->onRequestQuit = [this] { requestQuit(document->handle); };
        document->onQuitDecision = [this](bool approved) { onQuitStepDecision(approved); };
        document->onRequestSurfaceWindow = [this](window::WindowHandle h, std::uint64_t gen) {
            surfaceWindowForQuit(h, gen);
        };
        settings->onAppearanceChanged = [this](const AppearanceOptions& options) {
            if (document && document->isOpen()) document->applyAppearance(options);
        };
        settings->onOpenDocument = [this] { (void)openDocument(headless); };
        settings->onRequestQuit = [this] { requestQuit(settings->handle); };
        settings->onQuitDecision = [this](bool approved) { onQuitStepDecision(approved); };
        settings->onRequestSurfaceWindow = [this](window::WindowHandle h, std::uint64_t gen) {
            surfaceWindowForQuit(h, gen);
        };
    }

    bool openDocument(bool auditMode) {
        headless = auditMode;
        return document->open(auditMode, currentAppearance());
    }

    bool openSettings(bool auditMode) {
        headless = auditMode;
        const bool ok = settings->open(auditMode);
        if (ok && document->isOpen()) document->applyAppearance(settings->values());
        return ok;
    }

    bool openBoth(bool auditMode) {
        headless = auditMode;
        return openDocument(auditMode) && openSettings(auditMode);
    }

    std::vector<QuitTarget> collectOpenQuitTargets() const {
        std::vector<QuitTarget> targets;
        if (document && document->isOpen()) targets.push_back(QuitTarget::Document);
        if (settings && settings->isOpen()) targets.push_back(QuitTarget::Settings);
        return targets;
    }

    bool canBeginQuit(const std::vector<QuitTarget>& targets) const noexcept {
        for (auto target : targets) {
            if (target == QuitTarget::Document && document->chromeBlocked()) return false;
            if (target == QuitTarget::Settings && settings->chromeBlocked()) return false;
        }
        return !targets.empty();
    }

    void startQuitDrains(const std::vector<QuitTarget>& targets) {
        for (auto target : targets) {
            if (target == QuitTarget::Document) (void)document->beginQuitDrain();
            else (void)settings->beginQuitDrain();
        }
    }

    [[nodiscard]] window::WindowHandle inferQuitSource(
        window::WindowHandle explicitSource) const noexcept {
        if (explicitSource) return explicitSource;
        if (document && document->session() && document->session()->context().focused()) {
            return document->handle;
        }
        if (settings && settings->session() && settings->session()->context().focused()) {
            return settings->handle;
        }
        return {};
    }

    [[nodiscard]] app::WindowSession* resolveQuitSourceSession(
        window::WindowHandle targetHandle) const noexcept {
        if (!quitSourceHandle || quitSourceHandle == targetHandle) return nullptr;
        auto* s = application.session(quitSourceHandle);
        return (s && s->context().window) ? s : nullptr;
    }

    void activateWindowWithToken(window::WindowHandle targetHandle,
                                 std::uint64_t targetGen,
                                 std::string_view token) {
        auto* live = application.session(targetHandle);
        if (!live || live->context().windowGeneration != targetGen) return;
        if (auto* w = live->context().window) w->activate(token);
    }

    void surfaceWindowForQuit(window::WindowHandle targetHandle,
                              std::uint64_t targetGen) {
        auto* targetSess = application.session(targetHandle);
        if (!targetSess || targetSess->context().windowGeneration != targetGen) return;
        targetSess->show();
        if (auto* sourceSess = resolveQuitSourceSession(targetHandle)) {
            const WeakRef<WorkspaceApp> weakApp(*this);
            sourceSess->context().window->requestActivationToken(
                {}, [weakApp, targetHandle, targetGen](std::string token) {
                    weakApp.invoke([targetHandle, targetGen, token = std::move(token)](
                                       WorkspaceApp& app) {
                        app.activateWindowWithToken(targetHandle, targetGen, token);
                    });
                });
            return;
        }
        if (auto* w = targetSess->context().window) w->activate();
    }

    void requestQuit(window::WindowHandle sourceHandle = {}) {
        if (quitInProgress) return;
        auto targets = collectOpenQuitTargets();
        if (!canBeginQuit(targets)) return;
        startQuitDrains(targets);
        quitSourceHandle = inferQuitSource(sourceHandle);
        quitInProgress = true;
        quitQueue = std::move(targets);
        quitIndex = 0;
        const WeakRef<WorkspaceApp> self(*this);
        application.loop().post([self] {
            self.invoke([](WorkspaceApp& app) { app.finishQuitDrain(); });
        });
    }

    void finishQuitDrain() {
        if (!quitInProgress) return;
        if (document && document->isOpen() && document->hasActivePreedit()) {
            document->vetoForActivePreedit(true);
            return;
        }
        advanceQuit();
    }

    void abortQuit() {
        quitInProgress = false;
        quitSourceHandle = {};
        if (document) document->cancelPendingQuit();
        if (settings) settings->cancelPendingQuit();
        quitQueue.clear();
        quitIndex = 0;
    }

    bool allQuitTargetsStillValid() const {
        for (auto target : quitQueue) {
            if (target == QuitTarget::Document && !document->quitStillValid()) return false;
            if (target == QuitTarget::Settings && !settings->quitStillValid()) return false;
        }
        return true;
    }

    void finalizeQuit() {
        if (!allQuitTargetsStillValid()) {
            abortQuit();
            return;
        }
        quitInProgress = false;
        quitSourceHandle = {};
        const auto closing = std::move(quitQueue);
        quitQueue.clear();
        quitIndex = 0;
        for (auto target : closing) {
            if (target == QuitTarget::Document) document->finalizeQuitClose();
            else settings->finalizeQuitClose();
        }
    }

    void advanceQuit() {
        if (!quitInProgress) return;
        if (quitIndex >= quitQueue.size()) {
            finalizeQuit();
            return;
        }
        if (quitQueue[quitIndex] == QuitTarget::Document) {
            document->evaluateQuitClose();
        } else {
            settings->evaluateQuitClose();
        }
    }

    [[nodiscard]] window::WindowHandle quitTargetHandle(QuitTarget target) const noexcept {
        return target == QuitTarget::Document ? document->handle : settings->handle;
    }

    void onQuitStepDecision(bool approved) {
        if (!quitInProgress) return;
        if (!approved) {
            abortQuit();
            return;
        }
        if (quitIndex < quitQueue.size()) {
            if (const auto confirmed = quitTargetHandle(quitQueue[quitIndex])) {
                quitSourceHandle = confirmed;
            }
        }
        ++quitIndex;
        advanceQuit();
    }

    void drainLoop() {
        while (application.loop().pumpNonBlocking()) {}
    }

    static bool clickOverlayButton(app::WindowSession& s, std::string_view id, float w, float h) {
        gfx::DrawList frame;
        auto& stack = static_cast<ui::OverlayStack&>(s.root());
        s.context().RenderFrame(stack, frame, w, h);
        if (!stack.top()) return false;
        auto* btn = dynamic_cast<ui::Button*>(stack.top()->find(id));
        if (!btn) return false;
        btn->activate(s.context());
        return true;
    }

    bool verifyAuditShortcutAndMenu(app::WindowSession& docSess) {
        auto& ctx = docSess.context();
        auto& root = static_cast<ui::OverlayStack&>(docSess.root());
        gfx::DrawList frame;
        document->editor->insert("hello");
        ctx.RenderFrame(root, frame, 860, 580);
        auto* wrapBtn = dynamic_cast<ui::ToolButton*>(root.find("document/toolbar/view.wordWrap"));
        if (!wrapBtn) return false;
        ctx.focus(wrapBtn, ui::FocusReason::Keyboard);
        const window::KeyEvent undoKey{
            window::Key::Z, 0, true, false, ui_detail::kPrimaryModifier, {}};
        if (!ctx.dispatch(root, undoKey) || !document->editor->text().empty()) return false;
        if (!document->menuBar->openMenu("edit", ctx)) return false;
        ctx.RenderFrame(root, frame, 860, 580);
        ctx.dispatch(root, window::KeyEvent{window::Key::Return, 0, true, false, 0, {}});
        return document->editor->text() == "hello";
    }

    bool verifyAuditPaletteAndToolbar(app::WindowSession& docSess) {
        auto& ctx = docSess.context();
        auto& root = static_cast<ui::OverlayStack&>(docSess.root());
        gfx::DrawList frame;
        const window::KeyEvent paletteKey{
            window::Key::K, 0, true, false, ui_detail::kPrimaryModifier, {}};
        if (!ctx.dispatch(root, paletteKey)) return false;
        ctx.RenderFrame(root, frame, 860, 580);
        auto* palette = dynamic_cast<ui::CommandPalette*>(root.top());
        if (!palette) return false;
        palette->setQuery("Select All");
        ctx.dispatch(root, window::KeyEvent{window::Key::Return, 0, true, false, 0, {}});
        if (document->editor->selectedText() != "hello") return false;
        auto* wrapBtn = dynamic_cast<ui::ToolButton*>(root.find("document/toolbar/view.wordWrap"));
        if (!wrapBtn) return false;
        const bool wrapBefore = document->wordWrap;
        wrapBtn->activate(ctx);
        return document->wordWrap == !wrapBefore;
    }

    static bool semanticClickSucceeded(const core::JsonValue& resp) {
        const auto* obj = resp.getIf<core::JsonValue::Object>();
        if (!obj || obj->contains("error")) return false;
        const auto it = obj->find("result");
        const auto* res = (it != obj->end()) ? it->second.getIf<core::JsonValue::Object>()
                                             : nullptr;
        if (!res) return false;
        const auto modeIt = res->find("mode");
        return modeIt != res->end() && modeIt->second == core::JsonValue("semantic");
    }

    bool verifyAuditSemanticClick(app::WindowSession& docSess) {
        const bool wrapBefore = document->wordWrap;
        agent::AgentBridge bridge(docSess.root(), docSess.context(), 860, 580);
        core::JsonValue::Object req{
            {"jsonrpc", "2.0"},
            {"id", std::int64_t{1}},
            {"method", "agent.act"},
            {"params", core::JsonValue::Object{
                {"target", core::JsonValue::Object{
                    {"semanticId", "document/toolbar/view.wordWrap"}}},
                {"action", "click"},
                {"mode", "semantic"},
            }},
        };
        if (!semanticClickSucceeded(bridge.handleRequest(core::JsonValue(std::move(req))))) {
            return false;
        }
        const auto* action = document->actions.find("view.wordWrap");
        if (!action || document->wordWrap != !wrapBefore ||
            action->checked != document->wordWrap) {
            return false;
        }
        if (!document->statusBar) return false;
        const std::string_view expected = document->wordWrap ? "Wrap" : "No wrap";
        return document->statusBar->segmentText("mode").starts_with(expected);
    }

    bool verifyAuditActions() {
        auto* docSess = document->session();
        return docSess && verifyAuditShortcutAndMenu(*docSess) &&
               verifyAuditPaletteAndToolbar(*docSess) && verifyAuditSemanticClick(*docSess);
    }

    bool verifyAuditDirtyCloseVeto(app::WindowSession& docSess) {
        if (!docSess.context().window->requestSize(900, 600)) return false;
        if (application.close(document->handle)) return false;
        drainLoop();
        if (document->closeState != WindowCloseState::Confirming) return false;
        if (!clickOverlayButton(docSess, "document/close-cancel", 900, 600)) return false;
        return document->closeState == WindowCloseState::Open &&
               document->editor->text() == "hello";
    }

    bool verifyReopenedAuditDocument() const {
        if (!document->isOpen()) return false;
        auto* reopenedWin = document->session()->context().window;
        if (!reopenedWin) return false;
        return reopenedWin->logicalWidth() == 900 &&
               reopenedWin->logicalHeight() == 600 &&
               document->editor->text().empty();
    }

    bool verifyAuditDiscardAndReopen(app::WindowSession& docSess) {
        if (application.close(document->handle)) return false;
        drainLoop();
        if (!clickOverlayButton(docSess, "document/close-discard", 900, 600)) return false;
        drainLoop();
        if (document->isOpen() || !settings->isOpen()) return false;
        if (!settings->actions.trigger("window.document")) return false;
        return verifyReopenedAuditDocument();
    }

    bool verifyAuditCloseVetoAndReopen() {
        auto* docSess = document->session();
        return docSess && verifyAuditDirtyCloseVeto(*docSess) &&
               verifyAuditDiscardAndReopen(*docSess);
    }

    bool verifyAuditLiveSyncAndQuit() {
        auto* setSess = settings->session();
        if (!setSess) return false;
        auto& setCtx = setSess->context();
        settings->controls[1]->activate(setCtx);
        if (!document->session()->context().compactDesktop()) return false;
        settings->cancelButton->activate(setCtx);
        if (document->session()->context().compactDesktop()) return false;

        requestQuit();
        application.run();
        return !document->isOpen() && !settings->isOpen();
    }

    int check() {
        auto* docSess = document->session();
        auto* setSess = settings->session();
        if (!docSess || !setSess) return 1;
        gfx::DrawList docFrame;
        gfx::DrawList setFrame;
        docSess->context().RenderFrame(docSess->root(), docFrame, 860, 580);
        setSess->context().RenderFrame(setSess->root(), setFrame, 640, 480);
        const auto docReport = agent::runAudits(docSess->root(), docSess->context(), docFrame);
        const auto setReport = agent::runAudits(setSess->root(), setSess->context(), setFrame);

        core::JsonValue::Array violations;
        doc_detail::appendReportViolations(violations, docReport, "document");
        doc_detail::appendReportViolations(violations, setReport, "settings");

        const bool workflowOk =
            docReport.passed && setReport.passed && verifyAuditActions() &&
            verifyAuditCloseVetoAndReopen() && verifyAuditLiveSyncAndQuit();
        const bool passed = workflowOk && violations.empty();

        core::JsonValue::Object out;
        out["passed"] = passed;
        out["violations"] = core::JsonValue(std::move(violations));
        core::JsonValue::Object wins;
        wins["document"] = docReport.toJson();
        wins["settings"] = setReport.toJson();
        out["windows"] = core::JsonValue(std::move(wins));
        std::cout << core::JsonValue(std::move(out)).serialize(2) << '\n';
        return passed ? 0 : 1;
    }

    int run(bool auditMode) {
        if (!openBoth(auditMode)) return 2;
        if (auditMode) return check();
        application.run();
        return 0;
    }
};

} // namespace nuski::settings
