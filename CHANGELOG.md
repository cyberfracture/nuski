# Nuski changelog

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
