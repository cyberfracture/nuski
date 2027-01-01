// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/dialogs/file_picker_dialog.h>

#include <nuski/core/unicode_norm.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/text_controls.h>

#include <algorithm>
#include <string_view>
#include <system_error>
#include <utility>

namespace nuski::dialogs {
using namespace ui;
namespace fs = std::filesystem;

namespace {
std::string labelFor(const fs::path& path) {
    try {
        auto chars = path.u8string();
        std::string result(chars.begin(), chars.end());
        if (core::isValidUtf8(result)) return result;
    } catch (const fs::filesystem_error&) {
        // Native names need not have a UTF-8 representation.
    }
    return {};
}

fs::path fromText(std::string_view text) {
    if (text.find('\0') != text.npos || !core::isValidUtf8(text)) return {};
    return fs::path(std::u8string(text.begin(), text.end()));
}

std::string titleFor(const FilePickerOptions& options) {
    if (!options.title.empty()) return options.title;
    switch (options.mode) {
    case FilePickerMode::OpenFolder: return "Choose folder";
    case FilePickerMode::OpenFileOrFolder: return "Choose file or folder";
    case FilePickerMode::SaveFile: return "Save file";
    case FilePickerMode::OpenFile: return options.multiple ? "Open files" : "Open file";
    }
    return {};
}

bool validLeaf(const fs::path& path) {
    return !path.empty() && path == path.filename() && path != "." && path != "..";
}

bool canSave(const fs::path& path, bool allowExisting) {
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (status.type() == fs::file_type::not_found) return true;
    return !error && allowExisting && fs::is_regular_file(status);
}
} // namespace

FilePickerDialog::FilePickerDialog(FilePickerOptions options)
    : ModalDialog(titleFor(options)), options_(std::move(options)) {
    semanticId = options_.semanticId;
    preferred = {700, 508};
    addNavigation();
    addListing();
    addActions();
    initializePath();
}

void FilePickerDialog::addNavigation() {
    const auto self = WeakRef(*this);
    auto& bar = body.emplace<FlexBox>(Direction::Row, 6.f);
    bar.align = Align::Center;
    auto& up = bar.emplace<Button>("Up", ButtonVariant::Outline);
    up.semanticId = semanticId + "/up";
    keep(up.clicked.connect(self, [](FilePickerDialog& d) { d.navigate(d.directory_.parent_path()); }));
    auto& home = bar.emplace<Button>("Home", ButtonVariant::Outline);
    home.semanticId = semanticId + "/home";
    keep(home.clicked.connect(self, [](FilePickerDialog& d) { d.navigate(d.options_.homeDirectory); }));
    address_ = &bar.emplace<LineEdit>();
    address_->semanticId = semanticId + "/input";
    address_->accessibleName = "Location";
    address_->sensitiveData = true;
    address_->flexGrow = 1;
    initialFocus = WeakRef<Widget>(*address_);
    keep(address_->enterPressed.connect(self, &FilePickerDialog::enterAddress));
    keep(address_->escapePressed.connect(self, &FilePickerDialog::reject));
    hidden_ = &bar.emplace<CheckBox>("Hidden files", options_.showHidden);
    hidden_->semanticId = semanticId + "/hidden";
    keep(hidden_->toggled.connect(self, [](FilePickerDialog& d, bool) { d.navigate(d.directory_); }));
}

void FilePickerDialog::addListing() {
    list_ = &body.emplace<TableView>();
    list_->semanticId = semanticId + "/files";
    list_->accessibleName = "Directory contents";
    list_->sensitiveData = true;
    list_->flexGrow = 1;
    list_->preferred.height = 270;
    list_->setColumns({{"name", "Name", 492, 120, false}, {"type", "Type", 124, 72, false}});
    const auto self = WeakRef(*this);
    keep(list_->rowActivated.connect(self, &FilePickerDialog::activateRow));
    if (options_.mode != FilePickerMode::SaveFile) {
        if (options_.multiple) list_->setSelectionMode(SelectionMode::Extended);
        return;
    }
    auto& bar = body.emplace<FlexBox>(Direction::Row, 10.f);
    bar.align = Align::Center;
    bar.emplace<Label>("File name", 13.f);
    fileName_ = &bar.emplace<LineEdit>();
    fileName_->semanticId = semanticId + "/name";
    fileName_->accessibleName = "File name";
    fileName_->sensitiveData = true;
    fileName_->flexGrow = 1;
    initialFocus = WeakRef<Widget>(*fileName_);
    keep(fileName_->escapePressed.connect(self, &FilePickerDialog::reject));
    keep(fileName_->enterPressed.connect(self, &FilePickerDialog::submit));
    keep(list_->selectionChanged.connect(self, [](FilePickerDialog& d, std::size_t index) {
        const auto& item = d.entries_.at(index);
        if (!item.folder) d.fileName_->setText(item.label);
    }));
}

void FilePickerDialog::addActions() {
    status_ = &body.emplace<Label>("", 13.f, true);
    status_->semanticId = semanticId + "/status";
    status_->allowElide = true;
    status_->sensitiveData = true;
    status_->preferred.height = 24;
    if (options_.acceptLabel.empty()) options_.acceptLabel = fileName_ ? "Save" : "Choose";
    auto& cancel = buttonBar.emplace<Button>("Cancel", ButtonVariant::Ghost);
    auto& submitButton = buttonBar.emplace<Button>(options_.acceptLabel, ButtonVariant::Primary);
    cancel.semanticId = semanticId + "/cancel";
    submitButton.semanticId = semanticId + "/submit";
    const auto self = WeakRef(*this);
    keep(cancel.clicked.connect(self, &FilePickerDialog::reject));
    keep(submitButton.clicked.connect(self, &FilePickerDialog::submit));
    keep(finished.connect(self, [](FilePickerDialog& d, bool ok) {
        if (ok && !d.accepted_.empty()) d.pathsAccepted.emit(std::move(d.accepted_));
    }));
}

bool FilePickerDialog::onKey(const KeyEvent& key, UiContext& ctx) {
    if (key.key != Key::Return) return ModalDialog::onKey(key, ctx);
    if (key.pressed) submit();
    return true;
}

void FilePickerDialog::initializePath() {
    std::error_code error;
    auto& home = options_.homeDirectory;
    home = home.empty() ? fs::current_path(error) : fs::absolute(home, error);
    auto initial = options_.initialPath;
    if (!initial.empty() && !fs::is_directory(initial, error)) {
        if (fileName_) fileName_->setText(labelFor(initial.filename()));
        initial = initial.parent_path();
    }
    if (initial.empty() || !navigate(initial)) navigate(home);
}

bool FilePickerDialog::fail(std::string message) {
    status_->accessibleName = std::move(message);
    return false;
}

bool FilePickerDialog::permitsFolders() const {
    return options_.mode == FilePickerMode::OpenFolder || options_.mode == FilePickerMode::OpenFileOrFolder;
}

bool FilePickerDialog::permitsFiles(const fs::path& path) const {
    if (options_.mode == FilePickerMode::OpenFolder) return false;
    return !options_.fileFilter || options_.fileFilter(path);
}

void FilePickerDialog::collect(const fs::directory_entry& item, std::vector<Entry>& entries) const {
    auto label = labelFor(item.path().filename());
    if (label.empty() || (!hidden_->states.checked && label.front() == '.')) return;
    std::error_code error;
    const bool folder = item.is_directory(error);
    if (!folder && (!item.is_regular_file(error) || !permitsFiles(item.path()))) return;
    entries.push_back({item.path(), std::move(label), folder});
}

bool FilePickerDialog::navigate(const fs::path& folder) {
    if (folder.empty() || folder.native().find(fs::path::value_type{}) != fs::path::string_type::npos)
        return fail("Enter a folder.");
    std::error_code error;
    const auto absolute = fs::canonical(directory_ / folder, error);
    if (error) return fail(error.message());
    const auto location = labelFor(absolute);
    if (location.empty()) return fail("The folder name cannot be displayed.");
    std::vector<Entry> entries;
    fs::directory_iterator it(absolute, error);
    while (!error && it != fs::directory_iterator{}) {
        collect(*it, entries);
        it.increment(error);
    }
    if (error) return fail(error.message());
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.folder != b.folder) return a.folder;
        return a.label < b.label;
    });
    if (absolute.has_relative_path()) entries.insert(entries.begin(), {absolute.parent_path(), "..", true});
    directory_ = absolute;
    address_->setText(location);
    display(std::move(entries));
    return true;
}

void FilePickerDialog::display(std::vector<Entry> entries) {
    list_->clearSelection();
    entries_ = std::move(entries);
    list_->setVirtualModel(entries_.size(), [this](std::size_t row, std::size_t column) {
        const auto& item = entries_.at(row);
        if (column == 0) return item.label;
        return item.folder ? std::string("Folder") : options_.fileTypeLabel;
    });
    list_->scrollTo(0, 0);
    status_->accessibleName = options_.hint;
}

void FilePickerDialog::activateRow(std::size_t row) {
    if (row >= entries_.size()) return;
    const auto& item = entries_[row];
    if (item.folder) {
        navigate(item.path);
        return;
    }
    if (fileName_) fileName_->setText(item.label);
    finishSelection({item.path});
}

void FilePickerDialog::enterAddress() { useAddress(true); }

void FilePickerDialog::useAddress(bool browse) {
    auto path = fromText(address_->text());
    if (path.empty()) {
        fail("Enter a file or folder.");
        return;
    }
    path = directory_ / path;
    std::error_code error;
    if (!fs::is_directory(path, error)) {
        finishSelection({path});
    } else if (browse || (!permitsFolders() && !fileName_)) {
        navigate(path);
    } else if (fileName_) {
        submitSave(path);
    } else {
        finishSelection({path});
    }
}

void FilePickerDialog::submit() {
    if (address_->text() != labelFor(directory_)) {
        useAddress(false);
    } else if (fileName_) {
        submitSave(directory_);
    } else {
        submitSelection();
    }
}

void FilePickerDialog::submitSave(const fs::path& folder) {
    const auto leaf = fromText(fileName_->text());
    if (!validLeaf(leaf)) {
        fail("Enter a file name.");
        return;
    }
    finishSelection({folder / leaf});
}

void FilePickerDialog::submitSelection() {
    std::vector<fs::path> paths;
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (!list_->isRowSelected(i)) continue;
        const auto& item = entries_[i];
        if (item.folder && (!permitsFolders() || item.label == "..")) continue;
        paths.push_back(item.path);
    }
    if (!paths.empty()) {
        finishSelection(std::move(paths));
        return;
    }
    const auto index = list_->selectedRow();
    if (index < entries_.size()) navigate(entries_[index].path);
    else if (permitsFolders()) finishSelection({directory_});
    else fail(options_.selectionRequired);
}

bool FilePickerDialog::validatePath(const fs::path& path) {
    if (!path.is_absolute()) return fail("Choose an available folder.");
    std::error_code error;
    if (permitsFolders() && fs::is_directory(path, error)) return true;
    if (!permitsFiles(path)) return fail("This file type is not available.");
    if (!fileName_) return fs::is_regular_file(path, error) || fail("Choose an available file or folder.");
    if (!validLeaf(path.filename()) || !fs::is_directory(path.parent_path(), error))
        return fail("Enter a file name in an available folder.");
    return canSave(path, options_.allowExisting) || fail("Choose a new file name.");
}

void FilePickerDialog::finishSelection(std::vector<fs::path> paths) {
    for (const auto& path : paths) {
        if (!validatePath(path)) return;
    }
    if (options_.validate) {
        auto message = options_.validate(paths);
        if (!message.empty()) {
            fail(std::move(message));
            return;
        }
    }
    accepted_ = std::move(paths);
    accept();
}
} // namespace nuski::dialogs
