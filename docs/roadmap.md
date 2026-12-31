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

## v0.8.0 · Distribution (shipped)

The shipped release includes relocatable SDKs, reference applications and a source archive. The standalone `examples/settings` project builds with an installed SDK. Consumers can check header and library versions with `<nuski/core/version.h>` and identify toolchain mismatches through `NuskiCompilerCheck.cmake`.

Maintainers sign archives and checksums with `scripts/sign_sdk.py`. Consumers can [verify them offline](../SECURITY.md#release-artifact-verification) with `verify_sdk.py`. The [clean-machine check](testing.md#release-artifact-checks) uses `scripts/run_clean_machine_verify.py` to build consumers without a checkout.

## v0.9.0 · Release candidate freeze (shipped)

Froze the documented C++ surface and all 20 exported targets (including `Nuski::editing`). Recorded deprecation metadata in the API specification, compiled [frozen consumers](compatibility.md#frozen-consumers), and qualified the standalone 20-module consumer (`tests/sdk_19mod`) after SDK relocation alongside the [migration guide](compatibility.md#migration-from-07-to-10).

## v1.0.0 · General availability (shipped)

Promoted from `v0.9.0` RC with zero public API declaration drift (`scripts/check_api_compat.py --exact v0.9.0`) after completing the [release qualification checklist](compatibility.md#candidate-checklist) across Linux, macOS Apple Silicon, and Windows 11 x64. Ships signed relocatable SDKs, standalone reference applications, the corresponding GPLv3 source archive, and the offline `SSHSIG` Ed25519 verifier. The `1.0.0` baseline is retained throughout `1.x` under the active [source stability policy](../GOVERNANCE.md#2-versioning--api-stability-policy).

## v1.1.0 · Window controls & dock chrome (shipped)

Added `dock::DockWorkspace::setPanelTabStripVisible`, cross-platform `window::Window::setAlwaysOnTop` and `setIdleInhibit`, `window::CursorShape::Hidden`, `window::MouseButton::X1`/`X2`, media/volume `window::Key` codes, and updated repository/licensing/signer endpoints to `kuzki.com`.

## v1.2.0 · Audio, Holo drafting & 22-module SDK (shipped)

Ships `Nuski::audio` (WAV decoder, 32-voice 4-bus mixer, multi-OS audio backends) and `Nuski::holo` (SIMD framebuffer, 2.5D/3D/geospatial rendering, technical pen-on-paper drafting engine, and native TrueType `AnnotationList` overlays), alongside GPU+CPU parity `DrawPrim` flags, streaming atlas slots, `Spring2D`, `WindowSession::onTick`, `UiContext::setCursorOverride`, the permanent `v1.1.0` compatibility baseline, and the 22-module standalone SDK consumer.

## v1.3.0 · Holo cartography & globe corrections (shipped)

Adds sphere-clipped `Nuski::holo` range-ring, radar-sweep, and great-circle corridor drafting helpers, improves continental land fill, polar hemisphere edges, lunar shading, and CAD mesh framing, fixes globe limb rejoin and split-coastline stitching, unifies `HoloViewport` wheel zoom direction, and registers the permanent `v1.2.0` compatibility baseline.

## v1.4.0 · Benchmark workbench and GPU presentation

The [workbench](benchmarks.md) compares visible desktop callbacks and offscreen results, shows Metal and D3D12 timings and retains rare stalls in sustained runs. Windows adds event-driven frame waits. Metal adds adaptive pacing. All three GPU backends store atlas pages in texture arrays. The [Qt Widgets migration guide](qt-migration.md) shows how to inventory forms and test a port.
