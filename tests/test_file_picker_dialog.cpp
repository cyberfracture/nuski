// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/dialogs/file_picker_dialog.h>

#include <nuski/ui/data_views.h>
#include <nuski/ui/text_controls.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {
using namespace nuski;
using namespace nuski::dialogs;
using namespace nuski::ui;
namespace fs = std::filesystem;
using Paths = std::vector<fs::path>;

void check(bool ok, std::source_location where = std::source_location::current()) {
    if (!ok) throw std::runtime_error("test_file_picker_dialog line " + std::to_string(where.line()));
}

struct Files {
    fs::path root;

    Files() {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root = fs::canonical(fs::temp_directory_path()) / ("nuski-picker-" + std::to_string(stamp));
        check(fs::create_directory(root));
    }
    ~Files() {
        std::error_code error;
        fs::remove_all(root, error);
    }
    void populate() const {
        check(fs::create_directory(root / "folder"));
        for (auto leaf : {"a.bin", "b.bin", "c.txt", ".hidden.bin", "folder/item.bin"})
            check(bool(std::ofstream(root / leaf) << "data"));
    }
};

struct Scene {
    UiContext ctx{gfx::FontFace::loadFile(NUSKI_TEST_FONT).value()};
    OverlayStack root;
    gfx::DrawList frame;
    std::vector<Paths> accepted;
    FilePickerOptions options;

    explicit Scene(const fs::path& base) {
        options.initialPath = options.homeDirectory = base;
        render();
    }

    void render() { ctx.RenderFrame(root, frame, 900, 650); }

    FilePickerDialog& open(FilePickerMode mode) {
        options.mode = mode;
        auto dialog = std::make_unique<FilePickerDialog>(options);
        auto& picker = *dialog;
        picker.keep(picker.pathsAccepted.connect([this](Paths paths) { accepted.push_back(std::move(paths)); }));
        root.push(std::move(dialog), ctx);
        render();
        return picker;
    }

    template<class T>
    T& child(std::string_view id) {
        auto* item = dynamic_cast<T*>(root.find(options.semanticId + "/" + std::string(id)));
        check(item != nullptr);
        return *item;
    }

    void key(Key code) {
        KeyEvent event;
        event.key = code;
        event.pressed = true;
        check(ctx.dispatch(root, event));
    }
};

void filteredOpen(const fs::path& base) {
    Scene scene(base);
    scene.options.semanticId = "batch";
    scene.options.multiple = true;
    scene.options.fileFilter = [](const auto& path) { return path.extension() == ".bin"; };
    scene.options.validate = [](const Paths& paths) { return paths.size() < 2 ? "Pick two files." : ""; };
    auto& picker = scene.open(FilePickerMode::OpenFile);
    auto& table = scene.child<TableView>("files");
    check(table.rowCount() == 4 && table.sensitiveData);
    check(table.selectionMode() == SelectionMode::Extended);
    auto& hidden = scene.child<CheckBox>("hidden");
    hidden.setChecked(true);
    check(table.rowCount() == 5);
    hidden.setChecked(false);
    auto& location = scene.child<LineEdit>("input");
    check(location.sensitiveData);
    location.setText("c.txt");
    scene.key(Key::Return);
    check(scene.root.top() == &picker && scene.accepted.empty());
    check(picker.navigate(base));
    table.selectRow(2);
    picker.submit();
    check(scene.child<Label>("status").accessibleName == "Pick two files.");
    table.selectionModel().toggleKey("3");
    scene.child<Button>("submit").activate(scene.ctx);
    check(!scene.root.top() && scene.accepted.size() == 1);
    check(scene.accepted.front() == Paths{base / "a.bin", base / "b.bin"});
}

void folders(const fs::path& base) {
    Scene scene(base);
    auto& picker = scene.open(FilePickerMode::OpenFolder);
    auto& table = scene.child<TableView>("files");
    check(table.rowCount() == 2);
    check(!picker.navigate("missing"));
    check(picker.directory() == base && table.rowCount() == 2);
    scene.ctx.focus(&table);
    table.selectRow(1);
    scene.key(Key::Return);
    check(picker.directory() == base / "folder" && table.rowCount() == 1);
    scene.child<Button>("up").activate(scene.ctx);
    check(picker.directory() == base);
    check(picker.navigate("folder"));
    scene.child<Button>("home").activate(scene.ctx);
    check(picker.directory() == base);
    table.selectRow(1);
    picker.submit();
    check(scene.accepted.size() == 1 && scene.accepted.front() == Paths{base / "folder"});
}

void mixedSelection(const fs::path& base) {
    Scene scene(base);
    scene.options.multiple = true;
    auto& picker = scene.open(FilePickerMode::OpenFileOrFolder);
    auto& table = scene.child<TableView>("files");
    table.selectRow(1);
    table.selectionModel().toggleKey("2");
    picker.submit();
    check(scene.accepted.size() == 1 && scene.accepted.front() == Paths{base / "folder", base / "a.bin"});
}

void saveFile(const fs::path& base) {
    Scene scene(base);
    scene.options.initialPath = base / "a.bin";
    auto& picker = scene.open(FilePickerMode::SaveFile);
    auto& name = scene.child<LineEdit>("name");
    check(name.text() == "a.bin" && name.sensitiveData);
    for (const auto* invalid : {"a.bin", "../escape", ".", "", "folder"}) {
        name.setText(invalid);
        scene.key(Key::Return);
        check(scene.root.top() == &picker && scene.accepted.empty());
    }
    name.setText("result.bin");
    scene.key(Key::Return);
    check(!scene.root.top() && scene.accepted.size() == 1);
    check(scene.accepted.front() == Paths{base / "result.bin"});
    check(!fs::exists(base / "result.bin"));
    check(fs::file_size(base / "a.bin") == 4);
}

void cancelAndRetry(const fs::path& base) {
    Scene scene(base);
    scene.options.initialPath = base / "missing" / "unknown";
    auto& first = scene.open(FilePickerMode::OpenFile);
    check(first.directory() == base);
    scene.key(Key::Escape);
    check(!scene.root.top() && scene.accepted.empty());
    scene.render();
    auto& picker = scene.open(FilePickerMode::OpenFile);
    scene.child<TableView>("files").selectRow(2);
    check(fs::remove(base / "a.bin"));
    picker.submit();
    check(scene.root.top() == &picker && scene.accepted.empty());
    scene.child<LineEdit>("input").setText("folder/item.bin");
    scene.key(Key::Return);
    check(scene.accepted.size() == 1 && scene.accepted.front() == Paths{base / "folder" / "item.bin"});
}
} // namespace

int main() {
    Files files;
    files.populate();
    filteredOpen(files.root);
    folders(files.root);
    mixedSelection(files.root);
    saveFile(files.root);
    cancelAndRetry(files.root);
}
