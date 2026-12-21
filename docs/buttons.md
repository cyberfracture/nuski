# Desktop buttons

Link `Nuski::ui`. Open **Buttons** in `nuski_gallery` to try each style, change the size and use a compact toolbar. The [Gallery source](../src/gallery/buttons.cpp) also shows how to bind loading and enabled states to switches.

## Pick a style and size

| `ButtonVariant` | Appearance | Typical action |
| --- | --- | --- |
| `Primary` | Filled accent | Save, Apply |
| `Tonal` (default) | Raised surface | Cancel, Close |
| `Outline` | Transparent with a visible border | Browse, Import |
| `Ghost` | Transparent at rest | Dismiss, toolbar commands |
| `AccentText` | Accent text on a transparent surface | Change, Reset |
| `Danger` | Filled destructive color | Delete, Remove |

All six use theme tokens. `ButtonSize::Regular` gives a 34 logical pixel height and `ButtonSize::Compact` gives 30. An icon-only tool button is square. These are natural sizes. A parent can stretch a child, and `preferred`, `minSize`, `maxSize` and the DSL's `.size(width, height)` still apply. Use `Align::Center` on a toolbar row to keep natural heights.

```cpp
#include <nuski/ui/dsl.h>
using namespace nuski;
using namespace nuski::ui;

auto settingsActions() {
    return dsl::row(
        dsl::button("Browse…", ButtonVariant::Outline)
            .id("files/browse").buttonSize(ButtonSize::Compact),
        dsl::button("Reset", ButtonVariant::AccentText)
            .id("files/reset").buttonSize(ButtonSize::Compact)
    ).gap(8).build();
}
```

With the direct API, set `button.variant` and `button.buttonSize`. A button paints its `accessibleName`. Use a meaningful tooltip for `ToolButton`, which uses it as its accessible name even in icon-only mode. Set `showTextBesideIcon` to display the name next to the glyph or scale-aware mask. A captioned tool button can grow beyond its preferred width to fit the text. Set `maxSize.width` for a hard limit.

## Choose the interaction

- **Button and ToolButton** emit `clicked` on activation. A release outside the control cancels the click.
- **ToggleButton** keeps `states.checked` across clicks. Use `setChecked(bool)`, `toggled` or a two-way `.bind(Observable<bool>&)`. Use `ToggleSwitch` for an on/off setting.
- **MenuButton** builds a fresh `PopupMenu` on each opening. `triggered` receives the selected command key. Dismissing the menu emits no command.
- **SplitButton** has two focus targets. `primary.clicked` runs the default action and `menu.triggered` receives an alternative. The DSL routes these to `.onClick` and `.onTriggered`. A split button with ID `files/export` supplies `files/export/primary` and `files/export/options`. Set `menu.accessibleName` for a localized label.

Put menu controls inside an `OverlayStack`. Tab reaches each action. Return and Space activate the focused control. Down or F4 opens a menu and Escape closes it. Left and Right move between split targets, following the layout direction. The arrow sits on the trailing side. The popup anchors to the whole split button and adjusts to fit the window.

```cpp
#include <nuski/ui/dsl.h>
using namespace nuski;
using namespace nuski::ui;

auto fileToolbar(Observable<bool>& pinned, std::function<void(std::string)> exportFile) {
    auto root = std::make_unique<OverlayStack>();
    auto formats = [](PopupMenu& menu) {
        menu.addItem("png", "Export as PNG");
        menu.addItem("pdf", "Export as PDF");
    };
    auto row = dsl::row(
        dsl::toggleButton("Pin", false, ButtonVariant::Ghost)
            .id("files/pin").buttonSize(ButtonSize::Compact).bind(pinned),
        dsl::splitButton("Export", formats, ButtonVariant::Primary)
            .id("files/export").buttonSize(ButtonSize::Compact)
            .onClick([exportFile] { exportFile("png"); })
            .onTriggered(exportFile)
    ).gap(8).build();
    row->align = Align::Center;
    root->add(std::move(row));
    return root;
}
```

For a menu without a default command, use `dsl::menuButton("Export", formats).onTriggered(exportFile)` in the same row. Use `open(ctx)` to open it programmatically. It returns false if the control is unavailable, lacks an overlay host, is already open or has no visible commands.

## Show work in progress

Call `button.setLoading(true)` when a command starts and `button.setLoading(false)` on completion, cancellation or error. The caption gives way to three dots. The button keeps its layout, focus and accessible name and rejects further activation. Reduced motion keeps the dots still. Loading leaves `states.enabled` under application control. Set `.loading()` in the DSL for an initially busy button.

Run UI updates on the UI thread. When a job can outlive the view, use a `WeakRef<Button>` for its completion callback.

## Confirm a destructive action

A standard confirmation starts on its primary button. Choose `ConfirmationKind::Destructive` to focus Cancel and use the danger style for the explicit action. Return on Cancel and Escape both reject the dialog. Run the command only after an affirmative result.

```cpp
#include <nuski/ui/overlays.h>
using namespace nuski;
using namespace nuski::ui;

void confirmRemoval(OverlayStack& root, UiContext& ctx, std::function<void()> removeDraft) {
    auto dialog = std::make_unique<ConfirmDialog>(
        "Delete draft?", "This cannot be undone.", "Delete", ConfirmationKind::Destructive);
    dialog->semanticId = "drafts/delete";
    dialog->keep(dialog->finished.connect([removeDraft](bool accepted) {
        if (accepted) removeDraft();
    }));
    root.push(std::move(dialog), ctx);
}
```
