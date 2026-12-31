# Source compatibility and release qualification

## Supported surface

The compatibility checks cover public C++ declarations, headers, CMake target names and compiled consumer examples. The supported surface consists of documented headers under `include/nuski/` and their exported `Nuski::` targets. Internal `detail` namespaces, private members, files under `src/`, fixtures and examples are implementation details. Applications own their generated starter sources.

Nuski `v1.0.0` GA establishes the active `1.x` source-compatibility surface across all 20 exported `Nuski::` targets (promoted from `v0.9.0` RC with zero public API declaration drift, verified via `scripts/check_api_compat.py --exact v0.9.0`). Keep the `1.0.0` baseline and subsequent `1.x` minor-release baselines throughout `1.x`. Follow [Governance §2](../GOVERNANCE.md#2-versioning--api-stability-policy) for exceptions. Always rebuild static consumers for the target compiler and platform. Binary ABI compatibility is not guaranteed.

### Rules for 1.x maintainers

- Preserve valid documented calls, overload resolution, default arguments, enum values and aggregate initialization. Treat a newly ambiguous call as a break.
- Preserve documented subclassing of `Widget` and `Window`. Existing overrides must compile. New virtual extension points require defaults and a source-compatibility review.
- Deprecate with a replacement and compile a migration example. Keep deprecated public APIs available until the next major release, subject to the documented exceptions.
- Run `scripts/check_api_compat.py` against every registered snapshot. Register a release using the actual tagged API JSON compressed with gzip, an independent reviewed-change file and a frozen consumer. A declaration comparison cannot detect every change in source behavior.

## Migration from 0.7 to 1.0

### 0.7 → 0.8 — Select and verify the SDK

1. Match the archive to the [compiler matrix](#compiler--distribution-compatibility-matrix), [verify its signature](../SECURITY.md#release-artifact-verification) and extract it to a fresh prefix. Set `CMAKE_PREFIX_PATH` to that prefix in a new build directory, and reconfigure with a fresh build directory when switching between a source checkout and a packaged SDK. Match the compiler, target architecture and runtime — on MSVC this includes static vs. dynamic CRT (`/MT[d]` vs. `/MD[d]`) and Debug vs. Release iterator mode. Rebuild all static dependents.
2. Include `<nuski/core/version.h>` and link `Nuski::core` for version diagnostics. Use `NUSKI_VERSION_AT_LEAST(0, 8, 0)` for compile-time feature guards. Compare `nuski::core::version()` from the headers with `nuski::core::runtimeVersion()` from the linked library to diagnose mixed installations. For builds that still accept 0.7 headers, guard the include and all version checks with `#if __has_include(<nuski/core/version.h>)`.
3. Build the standalone [settings example](agent-quickstart.md#build-the-standalone-settings-example) from the extracted SDK to confirm package discovery independently of your application.
4. Check `ui::Widget` subclasses for `requestFrame()` name hiding. A subclass of `ui::Widget` inherits `void requestFrame() const`, which can hide an application helper of the same name. If the helper only requests a frame on the current window, replace `requestFrame(self.contextPtr())` with `self.requestFrame()`. This is safe before attachment and after detachment. Qualify any application helper that also performs other work.

### 0.8 → 0.9 — Review deprecations and 20-module RC updates

- **Deprecations:** Rebuild with warnings enabled. Check the RC API specification for declarations marked `NUSKI_DEPRECATED("use the replacement")`. Follow the replacement named in each diagnostic and test both old and new call sites during migration. If warnings block a staged upgrade, define `NUSKI_NO_DEPRECATED_WARNINGS` on the affected consumer target before including Nuski headers. Remove the definition after migration. It suppresses diagnostics without changing which declarations are available.
- **20th module (`Nuski::editing`) and editor helpers:** Applications using the new text model can request the `editing` CMake component or check `if(TARGET Nuski::editing)` in a source build. The target depends only on `Nuski::core`, and its selections and lines (`Selection`, `plan`, `Lines`, `transformLines`, `PieceBuffer`, `TextPage`, `Checkpoint`) use UTF-8 byte offsets. For visual caret motion in a shaped row, use `gfx::EditorRow` from `Nuski::gfx`. For variable-height blocks, use `richtext::BlockViewport` from `Nuski::richtext`.
- **Window reactivation, close ordering and notifications:** `WindowSession` restores an eligible focused control on reactivation, and a native close request follows queued input. Recheck editor focus after switching windows and confirm the last character is saved on close. `desktop::DesktopNotification::clicked` fires at most once per notification or replacement while `actionInvoked` still reports each server action.
- **Presentation clock and refresh queries:** `window::Window::presentationClockIsMonotonic()` defaults to `false`. Compare presentation timestamps with a monotonic clock only when the backend confirms compatibility. Treat zero from `window::Window::presentationRefreshNs()` as an unknown or variable refresh period. Both virtual queries have defaults for custom `Window` backends.

### 0.9 → 1.0 — Update CMake version requirements

Nuski `v1.0.0` GA has zero public API declaration drift from `v0.9.0` RC (`scripts/check_api_compat.py --exact v0.9.0`), so source code that compiled cleanly against `v0.9.0` compiles unchanged against `v1.0.0`. The installed package uses CMake `SameMajorVersion`, so a request for `0.9` excludes `1.0`. For a project supporting both release lines during transition, select the intended prefix and omit the version. Once targeting GA, require `1.0` to accept compatible `1.x` packages.

```cmake
# Target v1.0.0 GA and compatible 1.x releases
find_package(Nuski 1.0 CONFIG REQUIRED COMPONENTS app agent)

# If supporting both 0.9 and 1.0 prefixes during transition, omit the version:
# find_package(Nuski CONFIG REQUIRED COMPONENTS app agent)
```

### Historical exceptions for older consumers

- **Overload selection in 0.7.** Ordinary `list.select(index)` calls still work. The new two-argument overload makes `auto fn = &VirtualList::select` ambiguous. With `using nuski::ui::VirtualList;`, write `auto fn = static_cast<void (VirtualList::*)(std::size_t)>(&VirtualList::select);` to select the original overload.
- **Shared sprites in 0.6.** `UiContext::sprites` is a reference. Replace a pointer-to-member such as `&UiContext::sprites` with an accessor such as `[](nuski::ui::UiContext& ctx) -> auto& { return ctx.sprites; }`. Keep the shared text resources alive while using that reference. See the [reviewed declaration change](#reviewed-declaration-change) for cache keys and type checks.
- **Tray options from 0.1 or 0.2.** When migrating a tray from 0.1 or 0.2, set the `title`, `iconName`, `icon` and `menu` members of `desktop::TrayOptions` by name. The fourth field is now `icons`, the optional list of icon sizes. A positional initializer with the menu in that slot fails to compile.

## Compiler & Distribution Compatibility Matrix

Use these toolchains for the standard non-LTO Release SDKs. Check the actual compiler, architecture and runtime in `nuski-sdk.json` before choosing an archive.

| Platform | Compiler | Distribution requirements |
| --- | --- | --- |
| Ubuntu 24.04+ x86_64 | GCC 13 or Clang 18 | Use `libstdc++` with either compiler. |
| macOS 15+ arm64 | AppleClang | Target arm64 and respect the SDK deployment target. |
| Windows 11 x64 | MSVC | Build Release with the dynamic CRT (`/MD`). Build from source for Debug (`/MDd`) or static CRT (`/MT`, `/MTd`). |

During `find_package`, `NuskiCompilerCheck.cmake` checks architecture, Linux standard library and MSVC runtime settings — including multi-config Debug/Release iterator modes and all four CRT variants (`/MD`, `/MDd`, `/MT`, `/MTd`) across all 22 imported `Nuski::*` targets. LTO archives additionally require the same compiler family and major version. Prefer a matching archive or rebuild from source. Use `-DNUSKI_SKIP_COMPILER_CHECK=ON` only after independently confirming compatibility. It skips configuration checks and cannot make mismatched binaries compatible.

## Frozen consumers

The [release fixtures](../tests/fixtures/README.md) preserve API snapshots beginning with v0.2.2. The [installed SDK test](../tests/sdk/CMakeLists.txt) compiles prior consumer sources against current headers and libraries. Keep each tagged source unchanged.

| Baseline | Consumer and qualification scope |
| --- | --- |
| v0.3.0 | `frozen_consumer` builds the original starter. |
| v0.4.0 and v0.4.1 | `frozen_app` builds the shared managed starter, custom window and input visitor. The two tags have separate API checks. |
| v0.5.0 through v0.7.0 | `frozen_v050`, `frozen_v060` and `frozen_v070` cover input, shared resources and larger workloads respectively. |
| v0.8.0 | `frozen_v080` (`consumer-v0.8.0.cpp.in`) checks `<nuski/core/version.h>` compile-time and runtime version queries alongside the standalone settings example. |
| v0.9.0 (verified byte-identical at v1.0.0 GA) | `nuski-v0.9.0.json.gz` and `consumer-v0.9.0.cpp.in` cover the 20-module freeze (`Nuski::editing`, `gfx::EditorRow`, `richtext::BlockViewport`, presentation clock/refresh queries, and version checks). Verified byte-identical at `v1.0.0` GA via `scripts/check_api_compat.py --exact v0.9.0`, alongside the standalone all-module consumer (`tests/sdk_19mod`, 20 modules at `v0.9.0`/`v1.0.0` and 22 modules in `v1.2.0`). |
| v1.1.0 | `frozen_v110` (`nuski-v1.1.0.json.gz` and `consumer-v1.1.0.cpp.in`) checks `dock::DockWorkspace::setPanelTabStripVisible`, `window::Window::setAlwaysOnTop` and `setIdleInhibit`, `window::CursorShape::Hidden`, `window::MouseButton::X1`/`X2`, media/volume `window::Key` codes, and version parity. |
| v1.2.0 | `frozen_v120` (`nuski-v1.2.0.json.gz` and `consumer-v1.2.0.cpp.in`) checks `NUSKI_VERSION_AT_LEAST(1, 2, 0)` and header/runtime version parity, `Nuski::audio` WAV decoding and mixer playback, `Nuski::holo` framebuffer/drafting/annotated viewport APIs, `ui::Spring2D`, the added `gfx::PrimFlag` values, and `ui::UiContext::setCursorOverride`. |
| v1.3.0 | `frozen_v130` checks header and runtime versions, orthographic disc bounds, spherical interpolation, range rings, radar sweeps and great-circle corridors through installed `Nuski::holo` headers. |
| v1.4.0 | `frozen_v140` checks header and linked version parity, GPU-first windows, Metal pacing and drawable wait reporting. |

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

Rebuild the application and any static dependents with the same SDK. Version 0.7 retains the 0.6.0 declarations. Review [overload selection](#historical-exceptions-for-older-consumers) when taking a member address. Existing `Window` subclasses, `Widget` subclasses, `InputEvent` visitors, and frozen `v0.3.0`–`v0.6.0` consumers compile unchanged.

### Additive public APIs in 0.7

- **Large-table & list projection updates:** `ui::ItemModel::load(..., std::string_view supersedeKey)` adds an optional task superseding key for concurrent or per-range delayed page loads without canceling unrelated loads; `ui::KeyedSelectionModel::revision()` exposes a monotonic selection revision; `ui::TableView::rowsUpdated(first, last)` invalidates only the affected painted row range; and `ui::VirtualList` adds `spliceItems(...)`, `moveItem(...)`, `updateRange(...)`, and `select(index, bool reveal)` for in-place updates that preserve active scrollbar/reorder drag state and scroll anchors.
- **Document layout & rich-text editing:** `richtext::RichLayout::blockBounds()` exposes per-block layout rectangles; `richtext::DocumentView` adds `setScrollOffset(gfx::PointF)` and `scrollToBlock(std::size_t)` alongside implicit `DocPos` scroll anchoring across edits, resizes, zoom changes, and image updates; and `richtext::RichTextEditor::historyBytes()` reports live undo/redo delta memory usage (bounded to 8 MiB / 256 transactions).
- **Multi-window atlas sharing & software threading:** `gfx::DocumentImageCache` adds `revision()` and `entryRevision(documentGeneration, key)` for zero-copy cache invalidation; `gfx::SkylineAtlas` adds `pageContentEpoch(page)`, `dirtyRectSince(page, sinceSerial)`, and a `const` `touchPage(page)` overload so multiple presenters upload only incremental dirty rectangles without mutating shared atlas state; and `gpu::HybridPresenter::setSoftwareThreadPool(ThreadPool*) noexcept` lets `Application` share one worker pool across windows on software presentation paths.

The `v0.6.0` public API snapshot (`tests/fixtures/nuski-v0.6.0.json.gz`), empty reviewed-change list (`tests/fixtures/api-reviewed-v0.6.0.json`), and standalone frozen consumer (`frozen_v060`) are registered alongside `v0.2.2`–`v0.5.0` in `scripts/check_api_compat.py` and `tests/sdk/CMakeLists.txt`.

See the [desktop roadmap](roadmap.md) for subsequent milestones.

## Moving a 1.1 application to 1.2

Rebuild static dependents with the `v1.2.0` SDK. Existing `1.0` and `1.1` applications remain source-compatible without code changes; `find_package(Nuski 1.0 CONFIG REQUIRED ...)` continues to match `1.2.0` via `SameMajorVersion`, and projects adopting `1.2`-only APIs can require `1.2` or guard on `NUSKI_VERSION_AT_LEAST(1, 2, 0)`.

- **Opt-in modules (`Nuski::audio`, `Nuski::holo`):** Request `audio` and/or `holo` in `find_package(Nuski 1.2 CONFIG REQUIRED COMPONENTS ...)` (or check `if(TARGET Nuski::audio)` / `if(TARGET Nuski::holo)` in source builds). `Nuski::audio` depends on `Nuski::core` (plus platform audio backends); `Nuski::holo` depends on `Nuski::ui` and `Nuski::gfx`.
- **Additive rendering, motion & session APIs:** `gfx::PrimFlag` adds `Rotated`, `TileRepeat`, and `RoundedSprite`; `gfx::SkylineAtlas` adds streaming slot allocation and read-fence helpers; `ui::Spring2D` and additional `ui::Easing` values expand motion support; `app::WindowSession` adds `onTick` / `wakeTick()`; and `ui::UiContext` adds `setCursorOverride(...)`.

## Moving a 1.2 application to 1.3

Rebuild static dependents with the `v1.3.0` SDK. Existing `1.0` through `1.2` applications remain source-compatible without code changes; `find_package(Nuski 1.0 CONFIG REQUIRED ...)` continues to match `1.3.0` via `SameMajorVersion`, and projects adopting `1.3`-only APIs can require `1.3` or guard on `NUSKI_VERSION_AT_LEAST(1, 3, 0)`.

- **Additive holo cartographic drafting APIs:** `<nuski/holo/drafting_3d.h>` adds `holo::orthoGlobeDisc`, `holo::slerpGeoPoint`, `holo::drawGeoRangeCirclePen`, `holo::drawGeoRadarSweepPen`, and `holo::drawGreatCircleCorridorPen`.
- **Corrected holo presentation behavior:** globe limb clipping now rejoins visible horizon crossings in circular CCW order, split coastlines stitch into closed continental land rings, and `holo::HoloViewport` wheel zoom follows the documented `window::ScrollEvent` sign convention (`deltaY < 0` zooms in; `deltaY > 0` zooms out). Review visual expectations only if an application depended on the prior inverted zoom or limb-fill artifacts.

## Moving a 1.3 application to 1.4

Rebuild the application and its static dependencies together. Use `find_package(Nuski 1.4 CONFIG REQUIRED COMPONENTS app)` or guard the new fields with `NUSKI_VERSION_AT_LEAST(1, 4, 0)`.

- The default `window::WindowConfig::renderer` now selects `RendererPolicy::GpuFirst`. Set `RendererPolicy::HybridAuto` explicitly to preserve lazy setup. The managed application default already selected the GPU first.
- On macOS, `window::WindowConfig::lowLatencyMetal` controls two-drawable presentation and adaptive pacing. Set it to false for the previous behavior. `window::PresentResult::drawableWaitNs` measures time waiting for a Metal drawable and is zero when unavailable. Update structured bindings that unpack these aggregates by field count.
- On Windows, managed windows can process input and timers during frame-slot waits. See [Windows adapter selection](application.md#choosing-a-windows-gpu) before overriding the minimum-power preference.
- The [benchmark workbench](benchmarks.md) builds from the source checkout. The SDK still exports 22 modules.

## Moving a 1.4.0 application to 1.4.1

The public API declarations are unchanged. Rebuild static dependents to pick up the Direct3D 12 fix. For Windows Release builds with the dynamic CRT, use the MSVC 19.44 SDK or build Nuski with your own toolchain. Linking libraries built by MSVC 19.52 into a 19.44 application can fail with unresolved standard-library symbols.

## Candidate checklist

1. Verify the version, migration guide, tagged source, exact API spec, license notices and release notes. Run `python3 scripts/quality.py all` and collect the CI reports on Linux, Windows and macOS.
2. Run the starter and settings application through both installed SDK and FetchContent tests. Run both gallery audits and layout sweeps. Record native accessibility discovery and actions for two windows. Close each in turn and verify that the remaining window still responds.
3. In a dedicated desktop session, test clipboard exchange and drag in both directions with an independent editor and file manager. Include two windows, Escape, source closure, rejection, Unicode paths, multi-file copy and unsupported formats. Verify one terminal notification and no duplicate file delivery. Check focus after modal dismissal, IME composition, scaling across monitors and native title bars.
4. Compare at least three Release benchmark reports per revision on the same physical machine. Keep CPU, toolchain, power settings and workload fixed. Preserve the allocation and timing gates in [testing](testing.md). Compare the managed probe, settings and galleries separately using `binary-sizes.json`. The 1.5 MiB limit applies only to the stripped low-level probe.
5. Build a clean distribution SDK as shown below. Retain the signed SDK, reference applications, corresponding source, signed checksums, compiler and platform details and [clean-machine verification reports](testing.md#release-artifact-checks). The script normalizes archive metadata for identical build inputs. Compilers may still embed timestamps or build paths in their outputs.

## Distribution builds

```sh
cmake --preset sdk
cmake --build --preset sdk --parallel 2
python3 scripts/package_sdk.py build/sdk
python3 scripts/package_sdk.py build/sdk --reference-apps --source-archive
```

The `sdk` preset builds Release libraries and demos without test hooks, local font fixture paths or link-time optimization. Consumers still need a compatible C++ toolchain and runtime. To ship a separate LTO build for a matching toolchain, configure a fresh directory with `cmake --preset release -B build/sdk-lto -DNUSKI_BUILD_TESTS=OFF -DNUSKI_REQUIRE_LTO=ON`. Build and package that directory separately. The archive's `nuski-sdk.json` records the compiler, version, build configuration, LTO and test settings.

The package commands stage local files only. The source archive defaults to `HEAD`, so build from the same clean revision. Follow the [signing and verification steps](testing.md#release-artifact-checks). Publish a release candidate after the automated checks pass, and promote to a GA release only after all cross-OS qualification evidence is collected and regressions are resolved (`v1.0.0` GA was promoted from `v0.9.0` RC with zero public API declaration drift).

The `installed_sdk` test builds the `sdk` preset in a separate directory and tests the extracted distribution, including the registered [frozen consumers](#frozen-consumers). The Linux, macOS and Windows jobs retain the verified ZIP and matching checksum. To recheck the same artifact with another compatible toolchain, run `python3 tests/test_installed_sdk.py path/to/nuski.zip c++` with its adjacent `.zip.sha256` file. Pass `--lto` only for a separately packaged LTO build.

The v0.4.1 starter and API specification are byte-identical to v0.4.0. The two releases share frozen consumers and retain separate declaration checks. For 0.4.x maintenance tags run `python3 scripts/check_api_compat.py --exact v0.4.0` to catch additions as well as removals. Similarly, `v1.0.0` GA is byte-identical to `v0.9.0` RC (verified with `python3 scripts/check_api_compat.py --exact v0.9.0`).
