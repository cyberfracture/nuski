# Source compatibility and release qualification

## Supported surface

The compatibility checks cover public C++ declarations, headers, CMake target names and compiled consumer examples. The supported surface consists of documented headers under `include/nuski/` and their exported `Nuski::` targets. Internal `detail` namespaces, private members, files under `src/`, fixtures and examples are implementation details. Applications own their generated starter sources.

Before 1.0, document incompatible changes with a migration example and review each affected baseline separately. At 0.9, freeze the documented surface for the release candidate. Keep the 1.0 baseline and subsequent minor-release baselines throughout 1.x. Follow [project governance](../GOVERNANCE.md) for exceptions. Always rebuild static consumers for the target compiler and platform. Binary ABI compatibility is not guaranteed.

### Rules for 1.x maintainers

- Preserve valid documented calls, overload resolution, default arguments, enum values and aggregate initialization. Treat a newly ambiguous call as a break.
- Preserve documented subclassing of `Widget` and `Window`. Existing overrides must compile. New virtual extension points require defaults and a source-compatibility review.
- Deprecate with a replacement and compile a migration example. Keep deprecated public APIs available until the next major release, subject to the documented exceptions.
- Run `scripts/check_api_compat.py` against every registered snapshot. Register a release using the actual tagged API JSON compressed with gzip, an independent reviewed-change file and a frozen consumer. A declaration comparison cannot detect every change in source behavior.

## Moving a 0.4 application to 0.5

Rebuild the application and any static dependents with the same SDK. Existing input visitors and custom window subclasses require no changes. The optional window callbacks and editor interface are described in [Text input](text-input.md). Observe committed editor changes to track dirty state. Code that previously interpreted a preview as a deletion should remove that workaround.

Protected values and identifying strings are omitted from native accessibility output. Give private controls separate public labels and keep their private contents out of window titles. To composite a canvas behind a dock, opt in to [transparent root and panel drawing](desktop-foundations.md#show-an-external-image-through-a-dock-panel). Both backgrounds remain opaque by default.

## Moving a 0.5 application to 0.6

Rebuild the application and any static dependents with the same SDK. Existing `Window` subclasses, `Widget` subclasses, and `InputEvent` visitors continue to compile without source changes.

### Reviewed declaration change

- `ui::UiContext::sprites` changed from a value member (`SpriteAtlasCache`) to a reference (`SpriteAtlasCache&`) bound to `TextResources::sprites`, matching `GlyphAtlasCache& glyphs`. This allows multi-window applications sharing a `TextResources` instance to share color emoji sprites safely across windows. Standard member access (`ctx.sprites.atlas`, `ctx.sprites.get(...)`, `&ctx.sprites`) compiles unchanged; only code forming a pointer-to-member `&UiContext::sprites` or asserting the exact non-reference field type needs adjustment. Because windows sharing `TextResources` also share ordinary sprite keys in `SpriteAtlasCache`, prefix window-local image keys (for example `"window-a/avatar"`) or use content-addressed keys whenever two windows upload distinct images. `TextResources` and `GlyphAtlasCache` are now explicitly non-copyable. The reviewed transition is recorded across the `v0.2.2`–`v0.5.0` baselines in `tests/fixtures/api-reviewed*.json`.

### Additive public APIs in 0.6

- **Window state and presentation queries:** `window::Window::normalLogicalSize() const noexcept` and `window::Window::presentationState() const noexcept` are non-pure virtuals with safe defaults (`logicalSize()` and `{}`), so custom `Window` subclasses require no overrides while built-in backends report accurate floating bounds across maximize, minimize, fullscreen, tiled, and DPI changes.
- **Editor history queries:** `ui::LineEdit::canUndo() const noexcept` and `ui::LineEdit::canRedo() const noexcept` (inherited by `ui::TextEdit`) expose editor history availability without maintaining a duplicate `UndoStack`.
- **Typography, cell width, and color glyphs:** `gfx::FontMetrics` adds monospace, underline, and strikeout fields; `gfx::FontFace` adds `isFixedPitch()` and `hasColorGlyph()`; `gfx::defaultMonospaceFont()` discovers a system monospace font; `gfx::eastAsianCellWidth()` reports terminal cell width (`0`/`1`/`2`); and `ui::GlyphAtlasCache::setMaxPages()` configures the mask atlas page cap (`4`–`16`). `FontFace::bitmapStrike()` preserves native strike metrics while `UiContext` scales color bitmap strikes for display.
- **Layer-shell, external Vulkan rendering, and terminal windowing:** `window::WindowRole::LayerSurface`, `window::LayerShellConfig`, `window::WindowConfig::externalPresent`, `window::NativeSurfaceHandle::scale120`, extended `window::Key` values (`Key::Kp0`–`Key::Kp9`, `Key::KpEnter`, punctuation, and modifier keys; Linux XKB/Wayland now reports dedicated `Key::Kp0`–`Key::Kp9` and `Key::KpEnter` instead of `Key::Digit0`–`Key::Digit9` and `Key::Return` while keeping text input unchanged) and `KeyEvent::{keysym, baseKeysym}`, `gpu::ExternalVulkanRenderer` (`<nuski/gpu/external_vulkan_renderer.h>`), and defaulted `window::Window` virtuals for layer-shell control, deferred external present synchronization, PRIMARY selection, interactive move/resize, and presentation feedback.
- **Dock chrome styling:** `dock::DockChromeStyle`, `DockWorkspace::setChromeStyle()`, `DockWorkspace::setPanelTitle()`, and the `tabDoubleClicked` and `tabContextMenuRequested` signals.

The `v0.5.0` public API snapshot and frozen consumer (`frozen_v050`) are registered alongside the earlier release baselines in `scripts/check_api_compat.py` and the installed SDK test.

## Moving a 0.6 application to 0.7

Rebuild the application and any static dependents with the same SDK. Version 0.7 introduces **zero breaking public declaration changes** relative to 0.6.0; existing `Window` subclasses, `Widget` subclasses, `InputEvent` visitors, and frozen `v0.3.0`–`v0.6.0` consumers compile unchanged.

### Additive public APIs in 0.7

- **Large-table & list projection updates:** `ui::ItemModel::load(..., std::string_view supersedeKey)` adds an optional task superseding key for concurrent or per-range delayed page loads without canceling unrelated loads; `ui::KeyedSelectionModel::revision()` exposes a monotonic selection revision; `ui::TableView::rowsUpdated(first, last)` invalidates only the affected painted row range; and `ui::VirtualList` adds `spliceItems(...)`, `moveItem(...)`, `updateRange(...)`, and `select(index, bool reveal)` for in-place updates that preserve active scrollbar/reorder drag state and scroll anchors.
- **Document layout & rich-text editing:** `richtext::RichLayout::blockBounds()` exposes per-block layout rectangles; `richtext::DocumentView` adds `setScrollOffset(gfx::PointF)` and `scrollToBlock(std::size_t)` alongside implicit `DocPos` scroll anchoring across edits, resizes, zoom changes, and image updates; and `richtext::RichTextEditor::historyBytes()` reports live undo/redo delta memory usage (bounded to 8 MiB / 256 transactions).
- **Multi-window atlas sharing & software threading:** `gfx::DocumentImageCache` adds `revision()` and `entryRevision(documentGeneration, key)` for zero-copy cache invalidation; `gfx::SkylineAtlas` adds `pageContentEpoch(page)`, `dirtyRectSince(page, sinceSerial)`, and a `const` `touchPage(page)` overload so multiple presenters upload only incremental dirty rectangles without mutating shared atlas state; and `gpu::HybridPresenter::setSoftwareThreadPool(ThreadPool*) noexcept` lets `Application` share one worker pool across windows on software presentation paths.

The `v0.6.0` public API snapshot (`tests/fixtures/nuski-v0.6.0.json.gz`), empty reviewed-change list (`tests/fixtures/api-reviewed-v0.6.0.json`), and standalone frozen consumer (`frozen_v060`) are registered alongside `v0.2.2`–`v0.5.0` in `scripts/check_api_compat.py` and `tests/sdk/CMakeLists.txt`.

See the [desktop roadmap](roadmap.md) for subsequent milestones.

## Updating older applications to 0.8

Rebuild all consumers using the same checkout or installed SDK. A subclass of `ui::Widget` inherits `void requestFrame() const`. This member can hide an application helper of the same name. If the helper only requests a frame on the current window, replace `requestFrame(self.contextPtr())` with `self.requestFrame()`. This is safe before attachment and after detachment. Qualify any application helper that also performs other work.

When migrating a tray from 0.1 or 0.2, set the `title`, `iconName`, `icon` and `menu` members of `desktop::TrayOptions` by name. The fourth field is now `icons`, the optional list of icon sizes. A positional initializer with the menu in that slot fails to compile.

For an installed SDK, match the compiler, target architecture and runtime to the package. On MSVC this includes the static or dynamic runtime and the Debug or Release iterator mode. Reconfigure with a fresh build directory when switching between a source checkout and a packaged SDK.

### Changes in the development tree since v0.8.0

- Applications using the new text model can request the `editing` CMake component or check `if(TARGET Nuski::editing)` in a source build. The target depends only on `Nuski::core`. Its selections and lines use UTF-8 byte offsets. For visual caret motion in a shaped row, use `gfx::EditorRow` from `Nuski::gfx`. For variable-height blocks, use `richtext::BlockViewport` from `Nuski::richtext`.
- `WindowSession` restores an eligible focused control on reactivation. A native close request follows queued input. Recheck editor focus after switching windows and the last character saved on close.
- `window::Window::presentationClockIsMonotonic()` defaults to false. Compare presentation timestamps with a monotonic clock only when the backend confirms compatibility. Treat zero from `presentationRefreshNs()` as an unknown refresh period. Both queries have defaults for custom backends.

## Candidate checklist

1. Verify the version, migration guide, tagged source, exact API spec, license notices and release notes. Run `python3 scripts/quality.py all` and collect the CI reports on Linux, Windows and macOS.
2. Run the starter and settings application through both installed SDK and FetchContent tests. Run both gallery audits and layout sweeps. Record native accessibility discovery and actions for two windows. Close each in turn and verify that the remaining window still responds.
3. In a dedicated desktop session, test clipboard exchange and drag in both directions with an independent editor and file manager. Include two windows, Escape, source closure, rejection, Unicode paths, multi-file copy and unsupported formats. Verify one terminal notification and no duplicate file delivery. Check focus after modal dismissal, IME composition, scaling across monitors and native title bars.
4. Compare at least three Release benchmark reports per revision on the same physical machine. Keep CPU, toolchain, power settings and workload fixed. Preserve the allocation and timing gates in [testing](testing.md). Compare the managed probe, settings and galleries separately using `binary-sizes.json`. The 1.5 MiB limit applies only to the stripped low-level probe.
5. Build a clean distribution SDK as shown below. Archive the ZIP, its SHA-256 file, compiler and platform details, corresponding source and test reports. The script normalizes archive metadata for identical build inputs. Compilers may still embed timestamps or build paths in their outputs.

## Distribution builds

```sh
cmake --preset sdk
cmake --build --preset sdk --parallel 2
python3 scripts/package_sdk.py build/sdk
```

The `sdk` preset builds Release libraries and demos without test hooks, local font fixture paths or link-time optimization. Consumers still need a compatible C++ toolchain and runtime. To ship a separate LTO build for a matching toolchain, configure a fresh directory with `cmake --preset release -B build/sdk-lto -DNUSKI_BUILD_TESTS=OFF -DNUSKI_REQUIRE_LTO=ON`. Build and package that directory separately. The archive's `nuski-sdk.json` records the compiler, version, build configuration, LTO and test settings.

The package command stages local files only. Publish a release candidate after the automated checks pass. Promote it to 1.0 only after all desktop evidence is collected and regressions are resolved.

The `installed_sdk` test builds the `sdk` preset in a separate directory and tests the extracted distribution, including the frozen v0.3.0, v0.4.0, v0.5.0 and v0.6.0 applications. The Linux, macOS and Windows jobs retain the verified ZIP and matching checksum. To recheck the same artifact with another compatible toolchain, run `python3 tests/test_installed_sdk.py path/to/nuski.zip c++` with its adjacent `.zip.sha256` file. Pass `--lto` only for a separately packaged LTO build.

The v0.4.1 starter and API specification are byte-identical to v0.4.0. The two releases share frozen consumers and retain separate declaration checks. For 0.4.x maintenance tags run `python3 scripts/check_api_compat.py --exact v0.4.0` to catch additions as well as removals.
