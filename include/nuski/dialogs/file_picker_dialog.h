// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/ui/overlays.h>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace nuski::ui {
class LineEdit;
class TableView;
}

namespace nuski::dialogs {
enum class FilePickerMode { OpenFile, OpenFolder, OpenFileOrFolder, SaveFile };

struct FilePickerOptions {
    FilePickerMode mode{FilePickerMode::OpenFile};
    // Start in a directory or at a file's parent. SaveFile also suggests its leaf name.
    std::filesystem::path initialPath;
    // The Home button and the fallback for an unavailable initial directory.
    // Defaults to the working directory.
    std::filesystem::path homeDirectory;
    bool multiple{}; // Open modes only.
    bool showHidden{}; // Show entries whose names start with a dot.
    bool allowExisting{}; // SaveFile only. The caller remains responsible for writing safely.

    // Applied to files in both the listing and submitted paths. Folders remain navigable.
    std::function<bool(const std::filesystem::path&)> fileFilter;
    // Optional final check. Return a nonempty message to keep the picker open.
    std::function<std::string(const std::vector<std::filesystem::path>&)> validate;

    std::string title;
    std::string acceptLabel;
    std::string hint;
    std::string fileTypeLabel{"File"};
    std::string selectionRequired{"Select a file."};
    std::string semanticId{"file-picker"};
};

// An in-process chooser for a local filesystem. No files are created or modified.
// Directory enumeration and callbacks run synchronously on the UI thread.
class FilePickerDialog final : public ui::ModalDialog {
public:
    explicit FilePickerDialog(FilePickerOptions options = {});
    const std::filesystem::path& directory() const noexcept { return directory_; }
    // Relative paths use the displayed directory. Failed navigation preserves the listing.
    bool navigate(const std::filesystem::path& folder);
    void submit();
    // Emitted once on successful submission, in display order. Paths are absolute.
    Signal<std::vector<std::filesystem::path>> pathsAccepted;
    bool onKey(const ui::KeyEvent&, ui::UiContext&) override;

private:
    struct Entry {
        std::filesystem::path path;
        std::string label;
        bool folder;
    };
    void addNavigation();
    void addListing();
    void addActions();
    void initializePath();
    bool permitsFolders() const;
    bool permitsFiles(const std::filesystem::path&) const;
    void collect(const std::filesystem::directory_entry&, std::vector<Entry>&) const;
    void display(std::vector<Entry>);
    void activateRow(std::size_t);
    void enterAddress();
    void useAddress(bool browse);
    void submitSelection();
    void submitSave(const std::filesystem::path&);
    bool validatePath(const std::filesystem::path&);
    void finishSelection(std::vector<std::filesystem::path>);
    bool fail(std::string message);

    FilePickerOptions options_;
    std::filesystem::path directory_;
    std::vector<Entry> entries_;
    std::vector<std::filesystem::path> accepted_;
    ui::LineEdit* address_{};
    ui::LineEdit* fileName_{};
    ui::CheckBox* hidden_{};
    ui::TableView* list_{};
    ui::Label* status_{};
};
} // namespace nuski::dialogs
