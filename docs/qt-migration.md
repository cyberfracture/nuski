# Port a Qt Widgets application to Nuski

Start with a user action that changes real state. For a download manager, select two rows, sort by rate, stop the selection, restart the app and check which jobs stayed stopped. That one test covers identity, selection, dispatch and persistence. Keep an untouched build of the Qt release as the reference.

## Inventory a release

Pin the source revision, build flags, optional plugins and translations. Run the following script against each clean source checkout. Save it as `inventory.py` outside the checkout. It uses only Python's standard library.

```python
from pathlib import Path
import json
import sys
import xml.etree.ElementTree as ET

root = Path(sys.argv[1]).resolve(strict=True)
forms = {}
for path in sorted(root.rglob("*.ui")):
    form = ET.parse(path).getroot()
    if form.tag != "ui" or not form.findtext("class"):
        raise ValueError(f"Invalid Designer form {path}")
    forms[path.relative_to(root).as_posix()] = {
        "class": form.findtext("class"),
        "widgets": sorted((w.attrib["name"], w.attrib["class"]) for w in form.iter("widget")),
        "actions": sorted(a.attrib["name"] for a in form.iter("action")),
        "connections": sorted([c.findtext(k, "") for k in ("sender", "signal", "receiver", "slot")]
                              for c in form.iter("connection")),
    }
if not forms:
    raise SystemExit("No Designer forms found. Check the root or inspect code-built widgets.")
print(json.dumps(forms, indent=2, sort_keys=True))
```

```sh
python3 inventory.py old/src > old.json
python3 inventory.py new/src > new.json
diff -u old.json new.json
git grep -nE 'addAction\(|QShortcut|connect\(|Q_INVOKABLE|Q_PROPERTY|QSystemTrayIcon' -- src
```

Use the last command inside each Git checkout. Designer misses runtime menus, delegates, implicit connections such as `on_actionOpen_triggered`, drag handlers, command-line entry points and services. A QML application also needs an inventory of bindings, registered types and JavaScript handlers. Record each command's stable ID, arguments, enablement, side effects, owner and acceptance test. Track each surface separately as native, hosted, missing or unverified.

## Choose who owns state

For an independent C++ model, remove Qt types at its public boundary first. Pass immutable data and domain IDs between the model and the view. For a model bound to QObject, a helper process can own the original event loop, settings, plugins and session. Use a private channel with a versioned protocol. Define maximum frame sizes, backpressure, error reporting and both shutdown directions. Keep file contents, paths, tokens and clipboard data out of diagnostics. Allow only the commands the interface needs.

A host can also pump a borrowed `nuski::EventLoop` on its owning thread with `pumpNonBlocking()`. Integrate wakeups and deadlines, guard against nested event loops and keep the loop alive until the application has released its windows. See [application lifecycle](application.md). Keep the adapter in the consuming application so building Nuski never requires Qt.

Give each test a new settings and data directory. Copy a small fixture when testing import. Never run two writers against one profile. Before switching interfaces, ensure lock, confirmation, focus and tray behavior remain coherent across both windows.

## Translate the widget tree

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
