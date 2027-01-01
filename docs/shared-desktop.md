# Shared desktop controls

Use these components in a native application with an `OverlayStack` at its root. The gallery and dialogs live in `Nuski::dialogs`, which already links `Nuski::ui`. Link `Nuski::core` alone for instance ownership without a user interface.

| Goal | Header under `nuski/` | Entry point |
| --- | --- | --- |
| Read a theme, customize colors or share a preset | `dialogs/appearance.h` | `appearance::Library`, `appearance::resolve` |
| Preview a complete appearance | `dialogs/appearance_gallery.h` | `appearance::gallery` |
| Build a searchable preferences dialog | `dialogs/preferences_dialog.h` | `dialogs::PreferencesDialog` |
| Browse files and folders within the app | `dialogs/file_picker_dialog.h` | `dialogs::FilePickerDialog` |
| Choose artwork for the current scale | `ui/app_icon.h` | `ui::AppIcon`, `ui::loadIconImage` |
| Tint a toolbar image | `ui/toolbar_button.h` | `ui::ToolbarButton` |
| Forward a second launch | `core/single_instance.h` | `core::SingleInstance` |
| Inventory a Qt Widgets project | `scripts/qt_migration.py` in the checkout or SDK data directory | [Migration guide](qt-migration.md) |

## Preview, apply and cancel

The application owns the live theme, the profile path and any custom drawing. Initialize a `Library` with a default theme such as `graphite`. Call `read(path)` when opening a profile. A failed read preserves the existing library. Keep that file intact until the user explicitly chooses to save a change.

```cpp
#include <nuski/dialogs/appearance_gallery.h>

void customize(nuski::ui::OverlayStack& stack, nuski::ui::UiContext& ctx,
               nuski::appearance::Library& live, std::function<void()> persist) {
    nuski::appearance::gallery(stack, ctx, live,
        [&ctx, &live, persist](const nuski::appearance::Library& draft, bool commit) {
            live = draft;
            ctx.setTheme(nuski::appearance::resolve(live.current).tokens);
            nuski::appearance::applyStyle(ctx, live.current);
            if (commit) persist();
        });
}
```

The references must outlive the dialog. The callback receives previews immediately. Cancel or Escape restores the opening snapshot. Apply delivers the final library with `commit` set. In `persist`, handle a false return from `Library::write` and show the user the error. Applications with multiple windows can refresh each context in the same callback.

The catalog contains System and 35 named themes. A library holds the current look and up to 64 saved looks. `encode` and `decode` exchange one version 1 look, including its font path. Check for a usable local font when loading a preset from another machine. Use `GalleryOptions` to label extra color roles, set zoom limits or paint each tile with a sample of your own content. Preserve role IDs when changing labels.

## Edit preferences

Build a vector of `PreferencePage` objects. Give each page a unique title. Its groups contain fields with stable, unique keys. A boolean renders a checkbox. An integer with choices renders a selector using a zero-based index. Other integers use bounded input. Strings support multiline editing and password masking. Mark private fields sensitive and keep secrets out of hints and keywords.

1. Construct a `PreferencesDialog` with the pages and the previously selected page title. Keep its `pageChanged` connection to remember navigation. Push the dialog onto the overlay stack.
2. On `submitted(changes, close)`, copy the changes into the application's draft. Changes are incremental since the previous staging operation. The dialog preserves edits across searches, page switches and validation failures.
3. Validate the whole draft before saving. On failure call `showError(key, message)` to reveal and focus a field even when a search hid it. After a successful Apply, call `acknowledge(saved)` with the committed values. On successful OK, call `accept()`.
4. On `finished(false)`, discard outstanding draft changes. Values already applied remain saved.

Use `PreferenceAction` for a Browse or Test button. `stageChanges(prefix)` validates only matching keys and returns their changes without saving. Retain them in the same draft used by Apply. See `tests/test_preferences_dialog.cpp` for a working interaction test.

## Pick a path

`FilePickerDialog` is a themed, in-process chooser for local paths. Configure `FilePickerOptions::mode` for opening files, folders, either kind, or saving. `fileFilter` applies to typed and selected files. `validate` can reject the final selection with a message. Connect `pathsAccepted` before pushing the picker. It returns absolute paths in display order. The application performs any reads or writes and owns the overwrite policy.

The picker enumerates folders synchronously. For a platform picker or a remote filesystem, consider the `window::openFileDialogAsync` family in `Nuski::window`. Keep cancellation distinct from a positive selection.

## Build a toolbar

For full-color application artwork, call `ui::AppIcon::load(assets, "editor")` and `apply(context)` after creating the window. The loader checks flat PNGs such as `assets/icons/32.png` and `assets/editor-32.png`, plus standard hicolor paths such as `share/icons/hicolor/32x32/apps/editor.png` beside `share/editor`. Use `image(128)` for a tray image. The `draw` method selects a raster for the current physical size. Keep the icon alive while drawing it.

Create a `ui::ToolbarButton` with an accessible command name. Supply a decoded image from `ui::loadIconImage(path)` and a stable cache key with `setIconImage`. The button scales the image's alpha mask and gets its color from the current theme. Give different artwork different keys. Connect `clicked` to the same command as the menu item. Set `states.selected` for a latched command and update `framed` and `tinted` from the current look.

## Own a profile

Keep a `core::SingleInstance` alive for the entire session. Call `claim(lockFile)` before opening any writable profile state. A primary owner polls on the application loop. A secondary instance forwards one application-defined payload, then exits. An unavailable result carries an error. Use `InstanceMode::Exclusive` for a command-line mode that must never attach to an existing window.

`poll()` returns a request with a payload and the connected peer. Validate the payload before dispatch. Reply to each request with an application-defined result such as `request.peer.send("ok", 0)`. The secondary calls `forward(payload, reply, timeoutMs, &error)` and checks the result. A missing response fails the call without resending the request. Keep UI-thread operations nonblocking. Call `stopAccepting()` when the event loop stops. The lock protects profile data until `close()` or destruction. Leave the lock file in place. See `tests/test_single_instance.cpp` for forwarding, timeouts and replacement owners.
