# Text input in a desktop application

A user selects `name` in `New name`, starts composing `名` and presses Escape. The selection, value, model and undo history should be exactly as they were. If the user accepts the candidate, the editor changes to `New 名` once. One undo restores the old text and the original selection direction.

## Using built-in editors

`LineEdit`, `TextEdit` and `RichTextEditor` present the input method's temporary text as a preview. The editors lay out and draw that preview in place of the affected text. The committed document and selection remain available to application code. Bind a setting to `changed` on a plain editor or observe `documentChanged` on a rich editor. A candidate update never writes the setting. A commit starts its own undo entry, separate from nearby typing, subject to the editor's history limits.

Escape dismisses an active preview before the enclosing dialog or command palette can handle it. Return during composition belongs to the input method. Moving focus or replacing the document invalidates pending results. A rich editor rejects a replacement that would cross protected structure, such as a locked table cell. Deleting text around a rich selection preserves the selected spans.

The [application layer](application.md) connects the window and UI context. With a custom event loop, assign `ctx.window`, dispatch window input to the same root and call `ctx.RenderFrame` on that window's event-loop thread. Keep the context, window and root alive for the duration of each callback. Use `ctx.destroyLater` when a handler needs to remove its own widget.

## Privacy

Set `passwordMode` on a password field before accepting input. It masks the displayed text, suppresses the preview and disables copying and undo. Set `sensitiveData` on an editor or a containing widget to withhold private data from Nuski's automation and native accessibility output. A sensitive field still shows its value on screen unless password mode is enabled.

Nuski withholds surrounding text and document selection offsets from input methods for sensitive, password and read-only fields. The native accessibility bridges omit names, descriptions, semantic IDs, values, row keys, cell header strings, ranges and selection details for password and sensitive fields. They retain the role, UI state, hierarchy and geometry needed for navigation. Use a public label outside a sensitive container to explain what a field is for. Keep the window title and application-level announcements free of private values. An input method still processes the keys a user types. These controls govern the document data Nuski publishes.

## Platform behavior

| Platform | Behavior |
| --- | --- |
| Wayland | With text-input-v3, one `done` batch can delete surrounding bytes, insert a result and start the next preview. Changing focus or privacy clears the previous input state. A stale serial from an earlier editor cannot authorize a replacement. |
| macOS | The Cocoa text client translates UTF-16 selections and replacement ranges into UTF-8 document positions. It exposes only the available substring and rejects a range that splits a surrogate pair or crosses the published slice. |
| Windows | The Win32 input method handles composition results and cancellation, joins UTF-16 surrogate pairs and filters echoes of an accepted result within the native message batch. |
| X11 | The XCB backend uses the keyboard layout supplied through XKB. Wayland text-input-v3 and an X11 input-method server are separate facilities. Nuski does not implement XIM. |

When checking a desktop, record `window.surfaceHandle().kind` and `window.decorationMode()`. If a Wayland compositor declines a system frame and a managed X11 display is available, a decorated window can use XCB. A successful XCB run only qualifies that backend.

## Implementing a custom editor

Subclasses of the built-in editors can filter native input in `onText` and `onPreedit`. To accept or transform an event, call the base handler once during the override. It uses the original replacement range and checks that the editor still owns the input. To reject the edit, return `false` without calling the base handler. A native request to delete an explicit range delivers an empty text event.

An existing `Widget` with the `TextInput` or `TextArea` semantic role can keep handling `onText` and `onPreedit`. This path provides no document slice. For range-aware editing, also implement `nuski::ui::TextInputTarget` from `<nuski/ui/text_input.h>`.

1. Return a borrowed view of the committed UTF-8 document, the anchor and cursor in bytes, revision, read-only flag and multiline flag from `textInputDocument()`. Keep the storage valid during the query. Increment the revision once per committed document or selection change, including changes from the model. Leave it unchanged during preview updates.
2. In `applyTextInput`, validate any editor-specific rules before mutating the document. A replacement is a half-open byte interval in the committed text. Without a range, use the current preview's replacement or the selection. An empty result without an explicit replacement leaves the document intact.
3. Apply a deletion and insertion as one history operation. With `preserveSelection`, delete just the portions of the range on either side of the selected text. Preserve selection direction. A missing or empty preview clears the previous preview. Honor `hideCursor` while drawing it.
4. Notify the window with `textInputChanged()` after a committed edit or selection change, and send the current caret rectangle in window logical pixels to `setImeCursorRect`. A change handler can move focus or replace the document. Check liveness before further UI work.
5. For accessible selection, return the committed offsets from `semanticTextInfo()`, advertise `SemanticAction::SetTextSelection` in `semanticActions()` and implement `setTextInputSelection(anchor, cursor)`. The rich editor maps these byte offsets back to block positions. It reports committed formatting while a preview is visible.

## Implementing a window backend

`Window::setTextInputClient` and `Window::textInputChanged` have default implementations. Existing window subclasses and exhaustive visitors of the ten `InputEvent` alternatives continue to compile. Rebuild static consumers with the headers and libraries from the same release.

The input client in `<nuski/window/text_input.h>` supplies two callbacks for use on the UI thread. `query` returns the current editor token and, when permitted, its surrounding text. `apply` accepts an edit tied to that token. An empty client ends the binding. A missing query result means the editor is unavailable. Discard buffered work on a focus change, window teardown or document replacement.

- `Identity` requests just the token. It covers the window generation, focus epoch, editor ID, revision and input flags.
- `Surrounding` requests up to 4,000 UTF-8 bytes, aligned to complete Unicode scalars. Both selection endpoints must fit. Embedded NULs, invalid UTF-8 in the slice and oversized selections suppress the entire slice.
- `Utf16` also requests the absolute UTF-16 offset of the slice start. `baseByte` is always the absolute UTF-8 start. Add it to `cursor` or `anchor` to recover a document byte position.

Treat a missing slice as unavailable. Never reuse earlier text, infer missing offsets or clamp an out-of-range replacement to a different selection. The UI rechecks the token at delivery and before showing a new preview after a commit. See [testing](testing.md#text-input) for the native and headless regression suites.
