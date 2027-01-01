# Port a Qt Widgets application to Nuski

Start with a user action that changes real state. For a download manager, select two rows, sort by rate, stop the selection, restart the app and check which jobs stayed stopped. That one test covers identity, selection, dispatch and persistence. Keep an untouched build of the Qt release as the reference.

## Inventory a release

Pin the source revision, build flags, optional plugins and translations. The [migration tool](../scripts/qt_migration.py) reads Designer XML with Python 3.10+ and its standard library. Run it from a Nuski checkout or from `share/nuski` in an extracted SDK. Use clean trees so generated forms and local experiments stay out of the comparison.

```sh
python3 scripts/qt_migration.py inventory old/src > old.json
python3 scripts/qt_migration.py inventory new/src > new.json
python3 scripts/qt_migration.py compare old.json new.json > changes.json
```

`compare` also accepts two source directories. Both forms of the command return JSON on standard output. A successful comparison can contain changes. Have the consuming application decide which changes block a release.

Each form has a source-relative path, a SHA-256 digest, a class and an inventory of named widgets and actions. A key such as `dialogs/editor.ui/save` identifies the same command after its caption changes or it moves within a menu. A renamed object or file appears as a removal and an addition. The digest also detects edits outside the modeled properties.

| Report | What to review |
| --- | --- |
| `actions`, `widget_ids` | Added, removed and changed IDs. Changed actions include labels and tooltips. |
| `menubars`, `menus`, `toolbars` | Ordered action and submenu IDs. Empty strings mark separators. |
| `shortcuts`, `item_text` | Designer key bindings and ordered item labels, including preference page names. |
| `signals`, `slots`, `connections` | Declarations and explicit connections. Each connection change lists the file, sender, signal, receiver and slot in order. |

For a release script, add the Nuski `scripts` directory to the Python import path. Keep application names, translations, command dispatch and version policies in the application repository. This example reads one menu and stops if the new form references an unknown command.

```python
from pathlib import Path
from qt_migration import inventory, menu_tree

report = inventory(Path("new/src"))
form = report["forms"]["dialogs/editor.ui"]
menus = menu_tree(form, "mainMenu")
known = {"save", "open", "quit"}
missing = set(form["actions"]) - known
if missing:
    raise SystemExit(f"Review new commands {sorted(missing)}")
```

`menu_tree` resolves nested menus by ID, rejects cycles and keeps the original labels. Strip mnemonics when projecting those labels into controls that display ampersands literally. Preserve doubled ampersands as a single visible character.

```sh
git grep -nE 'addAction\(|QShortcut|connect\(|Q_INVOKABLE|Q_PROPERTY|QSystemTrayIcon' -- src
```

Use the last command inside each Git checkout. Designer misses runtime menus, delegates, implicit connections such as `on_actionOpen_triggered`, drag handlers, command-line entry points and services. A QML application also needs an inventory of bindings, registered types and JavaScript handlers. Record each command's stable ID, arguments, enablement, side effects, owner and acceptance test. Track each surface separately as native, hosted, missing or unverified.

## Choose who owns state

For an independent C++ model, remove Qt types at its public boundary first. Pass immutable data and domain IDs between the model and the view. For a model bound to QObject, a helper process can own the original event loop, settings, plugins and session. Use a private channel with a versioned protocol. Define maximum frame sizes, backpressure, error reporting and both shutdown directions. Keep file contents, paths, tokens and clipboard data out of diagnostics. Allow only the commands the interface needs.

A host can also pump a borrowed `nuski::EventLoop` on its owning thread with `pumpNonBlocking()`. Integrate wakeups and deadlines, guard against nested event loops and keep the loop alive until the application has released its windows. See [application lifecycle](application.md). Keep the adapter in the consuming application so building Nuski never requires Qt.

Give each test a new settings and data directory. Copy a small fixture when testing import. Never run two writers against one profile. Before switching interfaces, ensure lock, confirmation, focus and tray behavior remain coherent across both windows.

## Verify a complete native migration

For a Qt-free deliverable, move the event loop, file dialogs, tray, settings and model ownership into the native application. Replace each Qt-dependent service with a portable library or Nuski implementation. Remove temporary helpers, fallback windows, launch switches and package dependencies. Keep the reference build outside the installed tree.

Use a private staging directory that contains only your application. On Linux the following commands check the installation, then sample a running copy. Use `ldd` only on artifacts you built or trust.

```sh
python3 scripts/qt_migration.py verify "$prefix"
python3 scripts/qt_migration.py verify "$prefix" --pid "$pid"
```

The first check examines installed filenames, symlinks and every ELF file, including bundled libraries and plugins. It fails on recognized Qt runtime or Python binding names, Designer or QML assets, links outside the prefix, missing libraries and inconclusive `ldd` output. A private prefix with no ELF files also fails.

The second check confirms that `/proc/<pid>/exe` belongs to the installation, reads loaded mappings and follows children of every thread. For an application that should run as one process, add `--no-children`. Repeat after opening each dialog, restoring from the tray and exercising plugins. A snapshot can miss short-lived children, and static linkage requires a separate review of build inputs and link maps. On other platforms, inspect library dependencies and loaded modules with platform tools.

Relocate the install and launch it without the checkout. Test a second launch against a disposable profile to verify forwarding. For each migrated command, inspect its effect on live application state and check persistence after restarting. A clean dependency report establishes only what those checks observed.

## Translate the widget tree

Use [shared desktop controls](shared-desktop.md) for appearance, preferences, file selection, toolbar icons and activation. Link only the modules that the application uses. The host still owns commands, profile paths and the decision to persist changes.

| Qt concept | Nuski starting point | Behavior to verify |
| --- | --- | --- |
| QApplication, QMainWindow | `app::Application`, `WindowSession`, `OverlayStack` | Last window, close veto, scale and saved bounds |
| QObject parents, deleteLater | `Widget::add`, `emplace`, `UiContext::destroyLater` | No synchronous deletion of a callback's owner |
| Signals, slots, QPointer | `Signal`, `Widget::keep`, `WeakRef` | Connections survive setup and expire safely |
| QAction, QShortcut, QMenu | `ActionRegistry`, `MenuBar`, `PopupMenu` | One command ID for shortcuts, toolbar and menus |
| QBoxLayout, QGridLayout | `FlexBox`, `GridBox` | Growth, minimum sizes, RTL, long translations |
| QListView, QTreeView, QTableView | `VirtualList`, `TreeView`, `TableView` | Stable row keys, sort, selection and context target |
| QSplitter, QTabWidget | `Splitter`, `TabBar` and content widgets | Persist ratios and selected keys |
| QLabel, QPushButton | `Label`, `Button` | Caption is `accessibleName`. Request a frame after direct changes |
| QLineEdit, QTextEdit | `LineEdit`, `TextEdit` | IME preedit, committed text, clipboard, undo and privacy |
| QCheckBox, QRadioButton, QComboBox | `CheckBox`, `RadioButton`, `ComboBox` | Checked and disabled states, groups, popup focus |
| QPalette, QStyle, QSettings for appearance | `appearance::Library`, `appearance::gallery` | Saved presets, preview, Cancel and restart |
| QToolButton | `ui::ToolbarButton` | Icon scaling, disabled tint, shortcut and checked state |
| Category list and stacked settings pages | `dialogs::PreferencesDialog` | Search, validation, masked secrets, Apply and Cancel |
| QFileDialog | `dialogs::FilePickerDialog` or a platform picker | File filters, selections, save policy and cancellation |
| QLockFile and QLocalServer for activation | `core::SingleInstance` | Concurrent launch, ownership, acknowledgment and shutdown |
| QDialog::exec | `ModalDialog` inside `OverlayStack` | Completion signal, cancel, focus return, no nested loop |
| QTimer, queued invoke | `EventLoop::addTimer`, `EventLoop::poster` | Coalesce refreshes and disconnect on close |
| QPainter, paintEvent | `Widget::paint`, `UiContext`, `gfx::Painter` | Logical coordinates for UI helpers, physical pixels for renderer calls |

Resolve exact signatures in the version being built. For example, run `python3 scripts/nuski_api.py --symbol TableView --full`. See [text input](text-input.md) and [compact desktop controls](compact-desktop.md).

## Bind a real command

Use [the starter setup](agent-quickstart.md) with `Nuski::app`. In this example the model outlives the widget tree. A worker should post the model update to the owning loop. Give the real command a stable ID and use the same handler for all entry points.

```cpp
#include <nuski/app/application.h>
#include <nuski/ui/controls.h>

int main() {
    using namespace nuski::ui;
    int queued = 0;
    nuski::app::Application app;
    auto root = std::make_unique<OverlayStack>();
    auto& panel = root->emplace<FlexBox>(Direction::Column, 8.f, 12.f);
    auto& count = panel.emplace<Label>("Queue is empty");
    count.semanticId = "queue/count";
    auto& add = panel.emplace<Button>("Add job", ButtonVariant::Primary);
    add.semanticId = "queue/add";
    add.keep(add.clicked.connect([&queued, label = nuski::WeakRef<Label>(count)] {
        ++queued;
        label.invoke([&](Label& target) {
            target.accessibleName = std::to_string(queued) + " queued";
            target.requestFrame();
        });
    }));
    if (!app.createWindow(std::move(root))) return 1;
    app.run();
}
```

For tables, call `setRowKeyProvider` with the persistent domain ID. Call `setVirtualModel` when the row set changes and `rowsUpdated` for changed cells. A sort gesture emits `sortChanged`. Apply it to the model and resolve selected IDs again when executing the command. Abort if a selected job vanished. Never send a destructive command by row number.

## Automate the next release

1. Resolve a stable tag to a commit and verify the expected source identity. Export a disposable tree. Keep local patches and generated artifacts separate.
2. Compare inventory, settings schema, public protocol and build options. Require exactly one match per source hook. Fail if the hook disappears or becomes ambiguous.
3. Build with the same optional features as the reference. Run upstream tests and a headless Nuski interaction test against the same UI factory used live. Assert state after the operation, including after restart. See [testing](testing.md).
4. Exercise a native window with real focus changes, file drop, HiDPI, keyboard navigation, tray restore and a cancelled close. Mark private controls with `sensitiveData` and password fields with `passwordMode`. Use synthetic data for captures.
5. Promote the tested lock only after the gates succeed. Keep the previous lock, executable and a compatible test profile available for rollback. A build passing and a form count matching establish different things from feature parity.
