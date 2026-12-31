# Nuski changelog

## [1.4.1] — 2026-12-31

- Fixed one-byte color differences along fractional rectangle edges on Microsoft's D3D12 Basic Render Driver. Tiles and bars on this adapter now use the same fixed-function blending as the general shader. Intel and NVIDIA keep the optimized paths.
- Added a Windows WARP regression test covering 17 disjoint tile scenes and 19 column scenes with exact pixel comparisons, including on machines with a hardware GPU.
- Preserved the v1.4.0 public API and added an installed SDK consumer for the GPU-first window and Metal pacing defaults.
- Built the Windows release SDK with MSVC 19.44 for Visual Studio 2022 users. The MSVC 19.52 candidate required standard-library symbols missing from 19.44.

## [1.4.0] — 2026-12-31

- Added a [Qt Widgets migration guide](docs/qt-migration.md) covering form inventory, widget mapping, stable selection and release checks.
- Registered the v1.3.0 API snapshot and a standalone cartography consumer for installed SDK tests.

- Added a [sustained Windows test](docs/benchmarks.md#sustained-windows-runs) to capture rare stalls across eight cycles in one window. NuskiBench can locate the launch, cycle and callback of the peak and export the entire run in chronological order.
- Fixed a Metal crash when the combined height of glyph or sprite pages exceeded the device texture limit. Metal, D3D12 and both Vulkan paths now use texture arrays. Added pixel tests for page selection and updates.
- Added per-launch median, P95 and P99 charts to NuskiBench. The sample view retains outliers and reports peak intervals. Added two separate Qt basic render loop comparisons on the RTX 3060.
- Reduced D3D12 work for dense disjoint tiles and narrow bars. Reused a bounded upload buffer per frame slot for small glyph and sprite edits.
- Added a Windows GPU preference for apps and benchmarks. NuskiBench can switch between Iris Xe and RTX 3060 recordings. Comparisons check the actual Direct3D adapter used by each framework.
- Added D3D12 rectangle and clear optimizations, with shader parity tests for fractional edges. Managed Win32 windows can process input and timers while waiting for a DXGI slot or a GPU fence.
- Added [Windows Qt Quick comparisons and a reproducible D3D12 trace](docs/benchmarks.md#windows-d3d12-vs-qt-quick). The workbench can zoom to peak samples and show the corresponding GPU, DXGI, presentation and interval measurements.
- Accelerated opaque pixel-aligned fills on Metal with packed instances, clipped batches and full-cover clears. Kept the general shader for complex primitives.
- Added two-drawable Metal presentation and adaptive timing for redraws requested inside `onFrame`. Set `WindowConfig::lowLatencyMetal` to false to disable both. Added `PresentResult::drawableWaitNs`.
- Added a [Metal comparison](docs/benchmarks.md#metal-on-macos) with the official Dear ImGui Metal backend. The workbench charts GPU time, host time, drawable wait and frame age and exports individual measurements.
- Added a [native benchmark workbench](docs/benchmarks.md) with interactive charts, report import, local measurements and CSV export. Five separate programs compare visible desktop cadence across Nuski, Qt Quick, Slint, Dear ImGui and Tauri. An optional offscreen suite verifies CPU-readable pixels.
- Changed the raw `WindowConfig` renderer default from `HybridAuto` to `GpuFirst`, matching managed windows. Explicit lazy initialization and software rendering remain available.
- Fixed initial redraw after Cocoa window exposure. Windowed D3D12 lets the compositor take the latest frame with tearing disabled. [Sustained testing](docs/benchmarks.md#sustained-windows-runs) still found occasional long waits on a hybrid Windows laptop using the discrete GPU.
- Accelerated software rendering of opaque, pixel-aligned rectangles, including clipped one- and two-pixel bars.
- Serialized Xvfb display allocation for the two parallel Linux window tests.

## [1.3.0] — 2026-12-29

- Added five `Nuski::holo` cartographic drafting helpers in `<nuski/holo/drafting_3d.h>`: `holo::orthoGlobeDisc`, `holo::slerpGeoPoint`, `holo::drawGeoRangeCirclePen`, `holo::drawGeoRadarSweepPen`, and `holo::drawGreatCircleCorridorPen` for orthographic globe bounds, spherical interpolation, sphere-clipped range rings and radar sweeps, and arrowed great-circle corridors.
- Upgraded `Nuski::holo` cartographic and technical drafting presentation with filled continental land rings across projections, polar hemisphere projection edge handling, lunar copperplate shading, and automatic CAD mesh framing margins.
- Fixed globe limb clipping inversion in `src/holo/drafting_geo.cpp` by replacing polygon-order stitching with circular CCW-sorted horizon-crossing rejoins; duplicate closing vertices are stripped during 3D clipping, grazing vertices cancel pairwise, and split coastlines stitch into closed continental rings.
- Unified `holo::HoloViewport::onScroll` mouse-wheel zoom direction with the documented cross-platform `window::ScrollEvent` convention in `<nuski/window/input.h>`: `deltaY < 0` zooms in and `deltaY > 0` zooms out.
- Registered the permanent `v1.2.0` API compatibility baseline (`nuski-v1.2.0.json.gz`, `api-reviewed-v1.2.0.json`, `consumer-v1.2.0.cpp.in`, `frozen_v120`).

## [1.2.0] — 2026-12-29

- Added the 21st module, `Nuski::audio` (`<nuski/audio/audio.h>`, `engine.h`, `mixer.h`, `wav.h`): zero-dependency RIFF/WAVE decoder (`audio::decodeWav`, `audio::loadWavFile`, `audio::AudioClip`), 32-voice 4-bus real-time-safe lock-free SPSC `audio::AudioMixer` (`kMaxVoices = 32`, `kAudioBusCount = 4`, `kCommandRingCapacity = 256`), and `audio::AudioEngine` supporting Linux PulseAudio/ALSA (via allowlisted `dlopen` of `libpulse-simple.so.0` and `libasound.so.2`), Win32 (`winmm`), macOS CoreAudio (`AudioToolbox`), and a `Null` backend.
- Added the 22nd module, `Nuski::holo` (`<nuski/holo/fb.h>`, `backdrop_cache.h`, `postfx.h`, `stage25d.h`, `mesh3d.h`, `geo.h`, `viewport.h`, `drafting.h`, `drafting_3d.h`, `annotation.h`): SIMD-accelerated (AVX2/NEON/SWAR) RGBA8 framebuffer and half-res Z-buffer (`holo::HoloFb`), LRU `holo::BackdropCache`, post-FX chain (`holo::applyAfterglow`, `holo::applyPostFx`, and light-paper aware `holo::applyLoupe`), 2.5D stage (`holo::OrthoCam25`, `holo::renderHeightfield3D`, `holo::renderStage25D`), parametric/indexed/planetary 3D renderers (`holo::ParametricMesh`, `holo::renderParametricMesh3D`, `holo::renderIndexedMesh3D`, `holo::renderPlanetSphere3D`, `holo::renderPlanetaryRings3D`), 6-projection cartography (`holo::GeoProjection`, `holo::GeoCamera`), and interactive `holo::HoloViewport` with retained `onRenderAnnotated`, `crispNearestWhenNative`, `onDoubleClicked`, `onHoverOverlay`, and two-stage parallel rasterization (`needsPrepare`, `prepareRender`, `commitPrepared`).
- Added the technical pen-on-paper drafting engine and native TrueType annotation overlay in `Nuski::holo`: `holo::DraftingPalette` (derived from `ThemeTokens`, plus `draftingPaletteBlueprint` and `draftingPaletteIndiaInk`), 4-nib ISO 128 strokes (`holo::PenNib`, `penLineAA`, `penPolylineDashedAA`, `penRingAA`, `penRingDashedAA`, `penMarker`), AET-clipped 5-style hatching (`holo::HatchStyle`, `fillHatchRect`, `fillHatchPoly`, `fillHatchUnderCurve`), marching-squares iso-contours (`drawContours`, `drawPaperHeatWash`), paper-occluded 3D hidden-line and Wright floating-horizon relief (`renderHeightfieldDrafting3D`, `renderRidgeRelief3D`, `renderMeshDrafting3D`, `renderIndexedMeshDrafting3D`, `renderStageDrafting25D`, `renderPlanetDrafting3D`, `renderRingsDrafting3D`), Swiss cartographic geo backdrops (`renderGeoDraftingBackdrop`, `drawGreatCirclePen`, `drawRadarSweepPen`, `drawGeoContours`), and contiguous-arena `holo::AnnotationList` replayed via `holo::renderAnnotations` with Imhof 8-position placement, 4-offset paper knockout halos, rules, leaders, and markers.
- Added GPU+CPU parity `gfx::PrimFlag` entries (`Rotated`, `TileRepeat`, `RoundedSprite`), streaming sprite atlas slots (`gfx::SkylineAtlas::allocateStreaming`, `pinPageForRead`, `pageReadPinned`, `pageStreaming`, `resetStreamingPageIfUnpinned`), analytical `ui::Spring2D` and extended `ui::Easing` curves (`CubicIn`, `CubicInOut`, `QuadOut`, `BackOut`, `ElasticOut`, `BounceOut`), `app::WindowSession::onTick` (with `wakeTick`), and `ui::UiContext::setCursorOverride`.
- Fixed cross-OS warning hazards in `Nuski::audio` and `Nuski::holo` under AppleClang ARM64 and MSVC `/W4 /WX`, registered the permanent `v1.1.0` compatibility baseline (`nuski-v1.1.0.json.gz`, `api-reviewed-v1.1.0.json`, `consumer-v1.1.0.cpp.in`, `frozen_v110`), upgraded the standalone all-module SDK consumer (`tests/sdk_19mod`) to all 22 modules, and extended `NuskiCompilerCheck.cmake` to map all 22 imported `Nuski::*` targets.

## [1.1.0] — 2026-12-29

- Added `dock::DockWorkspace::setPanelTabStripVisible` to show or hide the tab strip on single-panel dock leaves while preserving tab strips on multi-panel leaves.
- Added cross-platform `window::Window::setAlwaysOnTop` and `window::Window::setIdleInhibit` controls (best-effort, returning `false` where unsupported: Win32, Cocoa, and Headless implement both; Wayland implements `setIdleInhibit`; XCB implements `setAlwaysOnTop`), plus `window::CursorShape::Hidden`, `window::MouseButton::X1`/`X2` side mouse buttons, and media/volume `window::Key` codes (`MediaPlayPause`, `MediaStop`, `MediaNext`, `MediaPrev`, `VolumeUp`, `VolumeDown`, `VolumeMute`).
- Aligned repository links to `github.com/kuzkicom/nuski`, commercial licensing and security contact endpoints to `kuzki.com` (`https://kuzki.com/nuski/license`, `licensing@kuzki.com`, `security@kuzki.com`), and the OpenSSH `SSHSIG` release-signer principal label to `release@kuzki.com` (retaining the pinned Ed25519 release key `SHA256:1dNT0RAjkCrc+lZjvXlfRU5h43y/uO8wxYe2g58Td6I` and Cyber System Technologies LLC legal entity).

## [1.0.0] — 2026-12-28

**Nuski 1.0.0 General Availability (GA)**

- Promoted from `v0.9.0` RC with **zero public API declaration drift** (`scripts/check_api_compat.py --exact v0.9.0` byte-identical).
- Ships 20 acyclic static C++20 modules (`Nuski::core` through `Nuski::editing`) with zero third-party C/C++ libraries, activating the [1.x source-compatibility guarantee](GOVERNANCE.md#2-versioning--api-stability-policy) across all documented public headers and exported `Nuski::*` CMake targets.
- Completed cross-OS qualification across Linux (GCC and Clang, ASan/UBSan/LSan sanitizers, Release LTO, and clean-machine Ubuntu 24.04 Podman `--network=none` verification), macOS Apple Silicon (AppleClang and matched Release LTO A-B-B-A benchmarks), and Windows 11 x64 (MSVC, Visual Studio 17 2022 Release/Debug CRT guard checks, and matched Release LTO A-B-B-A benchmarks).
- Publishes signed relocatable SDKs, standalone reference applications, the corresponding GPLv3 source archive, and the pure-Python standard-library offline `SSHSIG` Ed25519 verifier (`scripts/verify_sdk.py`; see [release artifact verification](SECURITY.md#release-artifact-verification)).
- Preserves the [migration guide](docs/compatibility.md#migration-from-07-to-10) and [release qualification checklist](docs/compatibility.md#candidate-checklist) for `0.x` adopters upgrading to `1.0.0` (`find_package(Nuski 1.0 CONFIG REQUIRED ...)`).

## v0.9.0 — Release candidate

- Froze documented C++ declarations and all 20 exported CMake targets for v1.0.0 GA. Applied the [1.x compatibility rules](GOVERNANCE.md#2-versioning--api-stability-policy) and recorded deprecation metadata in the API specification.
- Added the 20th module, `Nuski::editing` (`<nuski/editing/text.h>`, `<nuski/editing/pages.h>`, `<nuski/editing/checkpoint.h>`), providing `Selection`, `plan`, `Lines`, `transformLines`, `PieceBuffer`, `TextPage`, and `Checkpoint` on top of `Nuski::core`.
- Added `gfx::EditorRow` (`<nuski/gfx/editor_row.h>`) for visual caret navigation and hit-testing in shaped rows, and `richtext::BlockViewport` (`<nuski/richtext/block_viewport.h>`) for variable-height block viewports.
- Updated `WindowSession` to restore an eligible focused control on reactivation and process queued input before native close requests; updated `desktop::DesktopNotification` so `clicked` fires at most once per notification or replacement while `actionInvoked` still reports each server action.
- Added defaulted `window::Window::presentationClockIsMonotonic()` and `window::Window::presentationRefreshNs()` queries for presentation timestamp and refresh-period reporting.
- Extended `NuskiCompilerCheck.cmake` to detect MSVC multi-config `/MT[d]` and `/MD[d]` runtime mismatches across all four CRT variants and map all 20 imported `Nuski::*` targets.
- Qualified the relocated SDK with the 20-module standalone consumer (`tests/sdk_19mod`) and frozen applications following the [release workflow](docs/compatibility.md#candidate-checklist) and [migration guide](docs/compatibility.md#migration-from-07-to-10).

## v0.8.0 — Distribution

- Added signed relocatable SDKs, reference application ZIPs and a corresponding source archive. The settings example builds independently against an installed SDK.
- Added header and linked-library version queries in `<nuski/core/version.h>` and toolchain checks in `NuskiCompilerCheck.cmake`.
- Added [offline verification](SECURITY.md#release-artifact-verification) and clean-machine tests that consume release archives without a checkout.

## v0.7.0 — Larger workloads

Added incremental list and table updates, document scroll anchoring, bounded rich editor history and shared atlas updates across windows.

## v0.6.0 — Application state

Expanded settings persistence, window restoration, editor history queries and external Vulkan presentation. Windows sharing text resources now share the sprite cache.

## v0.5.0 — Native desktop behavior

Extended text input and accessibility for plain and rich editors. Added opt-in transparency for root and dock panel drawing.

## v0.4.1 — Composition and distribution

Preserved selection and undo history during composition previews. Kept the v0.4.0 public declarations and starter unchanged.

## v0.4.0 — Managed applications

Introduced the managed application starter and a compatibility baseline for custom windows and input event visitors.

## v0.3.0 — Standalone starter

Provided the MIT-0 starter with reactive controls and headless auditing.

## v0.2.2 — API baseline

Established the earliest public API snapshot retained for [source compatibility checks](docs/compatibility.md).
