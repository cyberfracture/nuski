# Nuski changelog

## v0.9.0 — Release candidate (in progress)

- Freeze documented C++ declarations and all 19 exported CMake targets for v1.0.0 GA. Apply the [1.x compatibility rules](GOVERNANCE.md#2-versioning--api-stability-policy) and record deprecations in the API specification.
- Qualify the relocated SDK with a standalone 19-module consumer and frozen applications. Follow the [release workflow](docs/compatibility.md#candidate-checklist) and [migration guide](docs/compatibility.md#migration-from-07-to-10) before promotion.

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
