# Nuski changelog

## v0.9.0 — Release candidate (in progress)

- Freeze documented C++ declarations and all 20 exported CMake targets for v1.0.0 GA. Apply the [1.x compatibility rules](GOVERNANCE.md#2-versioning--api-stability-policy) and record deprecations in the API specification.
- Added the 20th module, `Nuski::editing` (`<nuski/editing/text.h>`, `<nuski/editing/pages.h>`, `<nuski/editing/checkpoint.h>`), providing `Selection`, `plan`, `Lines`, `transformLines`, `PieceBuffer`, `TextPage`, and `Checkpoint` on top of `Nuski::core`.
- Added `gfx::EditorRow` (`<nuski/gfx/editor_row.h>`) for visual caret navigation and hit-testing in shaped rows, and `richtext::BlockViewport` (`<nuski/richtext/block_viewport.h>`) for variable-height block viewports.
- Updated `WindowSession` to restore an eligible focused control on reactivation and process queued input before native close requests; updated `desktop::DesktopNotification` so `clicked` fires at most once per notification or replacement while `actionInvoked` still reports each server action.
- Added defaulted `window::Window::presentationClockIsMonotonic()` and `window::Window::presentationRefreshNs()` queries for presentation timestamp and refresh-period reporting.
- Extended `NuskiCompilerCheck.cmake` to detect MSVC multi-config `/MT[d]` and `/MD[d]` runtime mismatches across all four CRT variants and map all 20 imported `Nuski::*` targets.
- Qualify the relocated SDK with the 20-module standalone consumer (`tests/sdk_19mod`) and frozen applications. Follow the [release workflow](docs/compatibility.md#candidate-checklist) and [migration guide](docs/compatibility.md#migration-from-07-to-10) before promotion.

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
