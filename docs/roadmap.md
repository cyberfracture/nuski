# Desktop roadmap

The reference workload is an everyday desktop application with two windows, a settings dialog, text editing, keyboard shortcuts and a dense toolbar. The [settings example](../examples/settings/main.cpp) is the starting point. Milestones below describe the evidence needed to advance. They carry no fixed release dates.

## 0.4.1 · Composition and distribution

Keep the exact 0.4.0 public declarations and starter. In plain editors, a preview must leave the selected text, bound model and undo history intact. A commit replaces the selection once. Check this on the packaged SDK, including cancellation, reversed Unicode selections and the order of native events. Consume the extracted distribution on each supported OS.

## 0.5 · Native desktop behavior

- Bind input to the correct window and editor. Preserve selection and history across the [plain and rich input scenarios](text-input.md). Test stale results, platform replacement ranges and protected fields.
- Discover and operate two native windows through accessibility. Verify actual callbacks and the surviving window after each possible close order. Exclude protected content from published properties and notifications.
- Exercise transfers with independent clients. Record the actual backend, data formats, cancellation, rejected drops, source teardown and delivery counts. Check system title bars and mixed display scales.
- Keep host compositing opt-in. Transparent dock content and a transparent root affect the application's own drawing. They do not turn the top-level native window into a transparent desktop surface.

Run the [automated suites and isolated desktop checks](testing.md). Distinguish protocol tests, native callbacks and end-to-end desktop sessions when recording results.

## 0.6 · Application state

Build settings persistence and window restoration into the reference application first. Exercise Apply, Cancel, an interrupted write, a previous settings version and a missing display. Restore usable bounds at the current scale. Route application menus and document commands through the same action and shortcut scopes as the toolbar. Test unsaved documents, close vetoes and reopening before introducing more public abstractions.

## 0.7 · Larger workloads

Profile a large table, a document editor and multiple windows using representative data. Measure layout passes, allocations, memory and frame time separately. Keep selection and scroll anchors stable across edits, sorting, filtering and delayed data. Use matched physical hosts for timing comparisons. Add repeatable regression tests for each measured improvement.

## 0.8 · Distribution

Produce signed, versioned SDK archives and reference applications. Verify installation, relocation, compiler compatibility, license notices and checksums on clean machines. A consumer must be able to start from the published archive without a source checkout.

## 0.9 and 1.0 · Compatibility

Freeze the documented source surface for the release candidate. Publish migration guidance, compile frozen consumers and retest independent applications. Repeat the [release qualification checklist](compatibility.md#candidate-checklist) on the final candidate, including hands-on accessibility, input methods, drag sessions and display changes. Resolve regressions before the 1.0 tag and retain the 1.0 baseline throughout 1.x.
