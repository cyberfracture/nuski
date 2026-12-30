<div align="center">

<img src="docs/assets/nuski-icon.jpg" alt="Nuski Icon" width="128" height="128" />

# NUSKI

**The Zero-Dependency, GPU-First C++20 Native Desktop Application & UI Framework**

*Sub-millisecond 1080p microbenchmarks · Single-binary deployment · Zero MOC · Zero QML/JS VM · Zero 3rd-party C/C++ libraries*

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?style=for-the-badge&logo=cplusplus&logoColor=white" alt="C++20" />
  <img src="https://img.shields.io/badge/3rd--Party%20C%2FC%2B%2B-0%20Libraries-00E5FF?style=for-the-badge&labelColor=0F172A" alt="Zero 3rd-Party C/C++ Libraries" />
  <img src="https://img.shields.io/badge/Probe%20budget-1.5%20MiB-10B981?style=for-the-badge&labelColor=0F172A" alt="Stripped minimal probe budget 1.5 MiB" />
  <img src="https://img.shields.io/badge/CMake%20targets-22-06B6D4?style=for-the-badge&labelColor=0F172A" alt="22 CMake targets" />
</p>

<p align="center">
  <img src="https://img.shields.io/badge/1080p%20CPU-2%2C097%20FPS-8B5CF6?style=flat-square&labelColor=0F172A" alt="1080p CPU 2097 FPS" />
  <img src="https://img.shields.io/badge/5%25%20Damage-10%2C872%20FPS-0EA5E9?style=flat-square&labelColor=0F172A" alt="5% Damage 10872 FPS" />
  <img src="https://img.shields.io/badge/100K%20List-41%2C380%20FPS-10B981?style=flat-square&labelColor=0F172A" alt="100K List 41380 FPS" />
  <a href="https://github.com/kuzkicom/nuski/actions/workflows/quality.yml"><img src="https://github.com/kuzkicom/nuski/actions/workflows/quality.yml/badge.svg" alt="Nuski quality checks" /></a>
  <img src="https://img.shields.io/badge/Complexity-Max%20CCN%2010-3B82F6?style=flat-square&labelColor=0F172A" alt="Max CCN 10" />
  <img src="https://img.shields.io/badge/Platforms-Linux%20%C2%B7%20Windows%20%C2%B7%20macOS-334155?style=flat-square&labelColor=0F172A" alt="Linux Windows macOS" />
  <img src="https://img.shields.io/badge/License-GPLv3%20%7C%20Commercial-22C55E?style=flat-square&labelColor=0F172A" alt="GPLv3 or Commercial License" />
</p>

<sub>*Measurements and badges below reflect recorded Linux x86_64 `-O3 -flto` development builds and synthetic microbenchmarks (`bench_nuski`); results vary by hardware, OS, drivers, and workload and are not contractual warranties.*</sub>

<br />

<img src="docs/assets/nuski-hero.jpg" alt="Nuski — Zero-Dependency C++20 Native UI Framework" width="100%" />

</div>

---

**[Release status](CHANGELOG.md)** · **Nuski v1.2.0** is the current `1.x` release across all 22 exported CMake modules with active `1.x` source compatibility. See the [migration guide](docs/compatibility.md#migration-from-07-to-10) for upgrading from `0.x`.

## Why Nuski?

Modern desktop frameworks force an ugly compromise: ship **50–150+ MB** of Qt/Electron runtimes, meta-object preprocessors (`moc`), embedded JavaScript engines, and dozens of third-party C libraries (`ICU`, `HarfBuzz`, `FreeType`, `Skia`, `OpenSSL`, `SQLite`, `libdbus`) — or give up rich layout, complex scripts, accessibility, vector export, and developer ergonomics.

**Nuski refuses that trade-off.** Every core subsystem — from the 1-draw-call Vulkan/Metal/D3D12 SDF renderer and AVX2 software rasterizer to the OpenType/BiDi text shaper, pure C++20 D-Bus AT-SPI2/UIA/Cocoa accessibility bridges, recursive IDE docking workspace, 2D CSS Grid, spring/FLIP animation engine, Canvas2D/charts/vector PDF 1.4 writer, durable CRC32C WAL store, non-blocking HTTP/WebSocket stack (with pluggable TLS transport), and built-in F12 DevTools HUD — is written in **standard C++20** with **zero bundled third-party C/C++ framework libraries** (using platform OS APIs/runtime loaders and derived Unicode/CLDR data documented in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).

- **[Binary sizes](#binary-size-reference-release-lto-stripped)** are measured separately for a low-level headless probe, a minimal managed application, the two-window settings application and both galleries. The Linux CI report includes compiler and architecture details.
- **Tested rendering parity across CPU & GPU paths**: shared 256-entry stem-darkening LUT and SDF coverage math tested across scalar, SSE2, AVX2, NEON, Vulkan 1.1, Metal, and Direct3D 12 configurations.
- **Built for both humans and autonomous agents**: native F12 live inspector HUD, read-only passive audits, and deterministic NDJSON-RPC 2.0 automation with headless virtual clocks.
- **[Browse the documentation offline](docs/reading-offline.md)** with [Shadow Wiki](https://github.com/kuzkicom/shadow-wiki). Open the checkout, search by topic and follow links straight to the source.
- **[Application guide](docs/application.md)** shows how to open a GPU-first window, share resources across windows, and run the same widget tree headlessly. The [settings example](examples/settings/main.cpp) demonstrates keyboard navigation, live previews and close confirmation.
- **[Desktop state and background work](docs/desktop-foundations.md)** covers shared selection, asynchronous loading, scoped commands and undo history.
- **[Text input](docs/text-input.md)** explains composition, undo, privacy and native range handling for plain and rich editors.
- **[Quality checks](docs/testing.md)** treat compiler warnings as errors, run ASan, UBSan and LSan, compare GPU and CPU rendering, and exercise 432 Gallery and 432 Apex configurations. The complexity limit is 10 per function.

---

## 5-Minute Quickstart (Human & AI-Agent Friendly)

### 1. Consume via CMake `FetchContent` or Installed SDK

```cmake
include(FetchContent)
FetchContent_Declare(Nuski
  GIT_REPOSITORY https://github.com/kuzkicom/nuski.git
  GIT_TAG        v1.2.0
)
set(NUSKI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(NUSKI_BUILD_GALLERY OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(Nuski)

add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE Nuski::app Nuski::agent)
```

The starter links `Nuski::app` for managed windows and `Nuski::agent` for headless audits. With an installed SDK, use `find_package(Nuski 1.0 CONFIG REQUIRED COMPONENTS app agent)` and the same link line. Apps that manage their own event loop and presenter can still link `Nuski::ui` and `Nuski::gpu` directly.

For a prebuilt SDK, choose a [matching toolchain](docs/compatibility.md#compiler--distribution-compatibility-matrix) and [verify the signed ZIP offline](SECURITY.md#release-artifact-verification) with `verify_sdk.py` before extraction. Build the [standalone `examples/settings` project](docs/agent-quickstart.md#build-the-standalone-settings-example) without a checkout. Use `<nuski/core/version.h>` to compare the header and linked library versions.

### 2. Scaffold an App, Query Exact APIs, or Drive via MCP

```sh
# Scaffold a clean MIT-0 starter app or custom Widget subclass
python3 scripts/nuski_scaffold.py new-app my_app --out ./my_app
python3 scripts/nuski_scaffold.py new-widget StatusCard --out ./my_app/widgets

# Zero-hallucination API symbol lookup (used by coding agents)
python3 scripts/nuski_api.py --symbol dsl::col
python3 scripts/nuski_api.py --signals ToggleSwitch

# Launch the 5-tool pure-stdlib MCP server for headless visual & accessibility QA
python3 scripts/nuski_mcp.py --binary ./build/sanitize/nuski_gallery_apex
```

For AI coding assistants (Cursor, Claude Code, Codex, Antigravity, Copilot), point your agent at [llms.txt](llms.txt) and [docs/agent-quickstart.md](docs/agent-quickstart.md).

---

## Nuski vs Qt 6 — Speed, Footprint & Capabilities

<p align="center">
  <img src="docs/assets/nuski-vs-qt-performance.jpg" alt="Nuski vs Qt 6 — Speed, Binary Footprint & Zero Dependencies" width="100%" />
</p>

<br />

<p align="center">
  <img src="docs/assets/nuski-vs-qt-architecture.jpg" alt="Nuski vs Qt 6 — Architecture & Capabilities Comparison" width="100%" />
</p>

### Head-to-Head Comparison

| Dimension | **Nuski** | **Qt 6 (Widgets / Quick)** |
| --- | --- | --- |
| **Minimal Probe Footprint (Stripped)** | **1.01 MiB** Linux x86_64 headless probe (`nuski_minimal`) | Typically **50–150+ MiB** in bundled deployments with Qt shared libs, plugins & ICU data |
| **Full Workbench Footprint (Stripped)** | **2.94 MiB** Linux x86_64 (`nuski_gallery_apex`) | Typically **120–250+ MiB** with bundled Widgets/Quick + Charts + PDF + WebSockets + SQL |
| **Bundled 3rd-Party C/C++ Libraries** | **0** (`DT_NEEDED`: `libstdc++`, `libm`, `libgcc_s`, `libc` only; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)) | Commonly bundles external libs (`ICU`, `HarfBuzz`, `FreeType`, `OpenSSL`, `PCRE2`, `SQLite`, `libdbus`, ...) |
| **Language & Build Pipeline** | **Pure standard C++20** — zero `moc`, zero QML/JS VM, zero custom codegen | Requires `moc` / `rcc` / `uic` codegen + QML/JS runtime for modern UIs |
| **Declarative UI Ergonomics** | Macro-free **`nuski::ui::dsl`** (`dsl::col`, `dsl::grid`, `dsl::forEach` keyed reconciliation, lifetime-safe two-way reactive bindings) | Separate QML scripting language + C++/JS bridge boundary |
| **Reactive Dataflow** | O(n + D) depth-bucket `thread_local` `ReactiveScheduler` + `Observable<T>` / `Computed<T>` / `ReactiveBatch` (10k diamond nodes in **6.4 ms**) | Dynamic meta-object signals/slots or QML property bindings |
| **GPU Rendering Pipeline** | **Single-draw-call SDF + atlas** across Vulkan 1.1 (with scissor damage & validated pipeline cache), Metal, and Direct3D 12 | Multi-pass RHI / Qt Quick Scene Graph or QPainter backing store |
| **CPU Fallback & Determinism** | Tile-binned 64×64 dirty-damage **AVX2 / SSE2 / NEON** rasterizer — **2,097 FPS** full 1080p, **10,872 FPS** at 5% dirty-tile incremental (**11,221 FPS** at 5.9% dirty area in microbenchmarks), tested parity across SIMD tiers | `QRasterPaintEngine` (single-threaded CPU rasterizer) |
| **Typography & World Scripts** | Built-in TTF/TTC/CFF/Variable (`fvar`/`avar`/`gvar`) & Color (`COLRv0`/`CBDT`/`sbix`) fonts, UAX #9 BiDi, UAX #14 line break, UAX #29 graphemes, OpenType GSUB/GPOS, Arabic/Indic/Thai shaping | Delegates to external `HarfBuzz` + `FreeType` + `ICU` |
| **Internationalization (`i18n`)** | Opt-in `Nuski::i18n` with **82 CLDR plural rule locales**, exact `DecimalOperand` parsing, and JSON catalogs — **0 ICU dependency** | External `lupdate`/`lrelease` `.qm` workflow + ICU runtime |
| **Native Accessibility** | Opt-in `Nuski::a11y`: **pure C++20 Unix-socket D-Bus wire codec + Linux AT-SPI2 (zero `libdbus`)**, hand-written Win32 UIA COM providers, macOS `NSAccessibilityElement` | External `libdbus` + platform accessibility plugin DLLs |
| **Layout & Motion** | Full **2D CSS Grid** (`MinMax`, spans, named areas, RTL), non-cyclic **Container Queries**, analytical **3-regime Springs**, and reentrancy-safe **FLIP** transitions | `QGridLayout` / `QBoxLayout` or QML anchors + basic easing animations |
| **IDE Docking & Multi-Window** | Opt-in `Nuski::dock` recursive `Split`/`Tabs` `DockWorkspace` with live drag-drop & versioned JSON persistence; native `xdg_popup`/XCB/Win32/Cocoa popups | `QDockWidget` (outer dock areas; add-ons such as KDDockWidgets or Qt-ADS needed for full IDE docking) |
| **2D Vector, Charts & PDF** | Opt-in `Nuski::canvas` (`Canvas2D`, TinySVG `<clipPath>`, 100k-pt M4/LTTB `ChartView` at **478 FPS**, QOI & Baseline JPEG) + `Nuski::pdf` (**Vector PDF 1.4**) | Separate add-on modules (`QtCharts`/`QtGraphs`, `QtSvg`, `QtPdf`) |
| **Embedded Store & Networking** | Opt-in `Nuski::store` (durable **CRC32C WAL + COW MVCC + reactive live queries**) + `Nuski::net` (non-blocking HTTP/1.1, full-duplex WebSocket, pluggable TLS stream transport) | `QtSql` (requires SQLite/DB drivers) + `QtNetwork` (OpenSSL plugin) |
| **Live DevTools & Automated QA** | Built-in **F12 `DevToolsInspector` HUD** (Tree/Contrast/Perf), **strictly read-only `auditPassive()`**, WCAG rendered-pixel contrast auditor, headless virtual-clock **NDJSON-RPC 2.0** | External GammaRay / Squish / manual screenshot tests |
| **Code Quality & Maintainability** | [Automated suites](docs/testing.md) enforce a maximum cyclomatic complexity of 10, sanitizers and Release budgets | Broad, mature C++ framework with meta-object tooling & extensive ecosystem |

<sub>*Qt is a registered trademark of The Qt Company Ltd. Nuski figures reflect stripped Linux x86_64 Release LTO builds (`bench_nuski`, `nuski_minimal`, `nuski_gallery_apex`) and are provided for informational comparison only, not as guaranteed specifications or warranties.*</sub>

---

## Verified Release LTO Benchmarks

> **Measurement Note:** The figures below come from synthetic development microbenchmarks (`./build/release/bench_nuski`, Linux x86_64 `-O3 -flto`, 8-thread `ThreadPool` where noted, 25 iterations p50). Throughput ("FPS") is calculated directly from measured per-operation times and does not represent sustained display refresh rates. Actual performance varies by hardware, drivers, compiler, OS, and application workload; no minimum performance is guaranteed.

| Benchmark | Measured p50 | Effective Throughput / Details |
| --- | ---: | --- |
| **`sw_present_1080p`** (8T full CPU render) | **476.9 µs** | **2,097 FPS** full 1920×1080 frame on CPU · `digestMatch = 1` |
| **`sw_present_1080p`** (8T 5% dirty-tile incremental) | **92.0 µs** | **10,872 FPS** incremental present · bit-exact parity |
| **`sw_1080p_full_vs_5pct_damage`** (8T / 1T incremental) | **89.1 µs / 149.9 µs** | **11,221 FPS** (8T) · **6,672 FPS** (1T) at 5.9% dirty area |
| **`widget_tree_1k_build`** (warm retained) | **52.5 µs** | **19,065 FPS** · 6,779 prims · 0 warm shape/ellipsize/raster misses |
| **`virtual_list_100k_scroll`** | **24.2 µs** | **41,380 FPS** scrolling 100,000 virtual items |
| **`table_view_100k_scroll`** | **61.5 µs** | **16,252 FPS** scrolling a 100,000-row multi-column table |
| **`glyph_raster_cold_vs_warm`** | **11.4 µs** warm | 0 warm rasterizations · 2.83 ms cold (191 glyphs) |
| **`audit_500_labels`** | **117.3 µs** | Rendered-background WCAG contrast + layout audit · 0 violations |
| **`event_loop_10k_burst`** | **770.3 µs** | 11,000 callbacks (**~14.3M callbacks/s**) |
| **`reactive_10k_fanout`** | **6.40 ms** | 10,000 `Computed<int>` diamond nodes · 10,000 notifications/batch |
| **`canvas_chart_100k_m4`** | **2.09 ms** | **478 FPS** M4+LTTB decimation of 100,000 points + `Canvas2D` paths |
| **`atspi_1k_getchildren`** | **891.2 µs** | 1,000-node AT-SPI2 D-Bus query over real Linux socketpair (**484.6 µs** wire) |
| **`store_wal_1k_tx`** (1k durable commits / recovery) | **56.7 ms / 927.3 µs** | ~56.7 µs/tx CRC32C WAL commit · sub-millisecond full recovery |
| **`bidi_shaping_1k_words`** | **19.93 ms** | 1,000 mixed Latin + Hebrew RTL words · 7,036 non-zero glyphs · 125 lines |

---

## Modular Architecture (`Nuski::*`)

<p align="center">
  <img src="docs/assets/nuski-architecture.jpg" alt="Nuski Engine Architecture — Acyclic Modular CMake Libraries" width="100%" />
</p>

Nuski provides **22 acyclic static CMake libraries**. Applications link the modules they use. The Linux CI size budget applies only to the low-level rendering probe.

```mermaid
flowchart TB
    subgraph OptIn["Opt-In Power Modules"]
        dock["Nuski::dock"]
        canvas["Nuski::canvas"]
        pdf["Nuski::pdf"]
        devtools["Nuski::devtools"]
        i18n["Nuski::i18n"]
        a11y["Nuski::a11y"]
        store["Nuski::store"]
        net["Nuski::net"]
        desktop["Nuski::desktop"]
        editing["Nuski::editing"]
        richtext["Nuski::richtext"]
        html["Nuski::html"]
        dialogs["Nuski::dialogs"]
        audio["Nuski::audio"]
        holo["Nuski::holo"]
        app["Nuski::app"]
    end

    subgraph CoreUI["UI & Agent Automation"]
        ui["Nuski::ui"]
        agent["Nuski::agent"]
    end

    subgraph Engine["Rendering & Platform Engine"]
        gfx["Nuski::gfx"]
        gpu["Nuski::gpu"]
        win["Nuski::window"]
    end

    core["Nuski::core"]

    app --> ui
    app --> gpu
    app --> a11y
    html --> richtext
    html --> core
    editing --> core
    richtext --> ui
    richtext --> gfx
    richtext --> pdf
    dialogs --> ui
    desktop --> core
    desktop --> gfx
    devtools --> agent
    devtools --> ui
    dock --> ui
    dock --> win
    canvas --> ui
    canvas --> gfx
    pdf --> gfx
    pdf --> core
    a11y --> ui
    a11y --> core
    i18n --> core
    store --> core
    net --> core
    audio --> core
    holo --> ui
    holo --> gfx
    agent --> ui
    agent --> gfx
    ui --> gfx
    ui --> win
    gpu --> gfx
    gpu --> win
    gfx --> core
    win --> core
    win --> gfx
```

### Core Modules
| Target | Responsibilities |
| --- | --- |
| **`Nuski::core`** | `Signal`/`WeakRef`, O(n+D) `thread_local` `ReactiveScheduler` (`Observable`/`Computed`/`ReactiveBatch`), `EventLoop` + `ReadinessSource`, `ThreadPool`, sorted-key `JsonValue`, `Url`, NFA `Regex`, durable `AtomicFile`/`fsyncDir`/`FileLock`/`FileWatcher`, IPC, `Process`, `CliParser`, `ThemeTokens` |
| **`Nuski::gfx`** | 64-byte `DrawPrim` + `ClipRect` POD scene, `DamageTracker`, isolated AVX2/SSE2/NEON `SoftwareBackend`, shared `sdf_common.h`, TTF/TTC/CFF/Variable/Color fonts, UAX #9 BiDi, UAX #14 line break, UAX #29 graphemes, OpenType GSUB/GPOS/Arabic/Indic/Thai shaper, Skyline atlas, PNG/TinySVG, `VectorSink` |
| **`Nuski::window`** | Shared per-loop Display/Session (`Wayland` + `xdg_popup`, `XCB`, `Win32`, `Cocoa`, `Headless`), generation-checked `WindowManager`, IME, clipboard, `SoftwarePresenter` |
| **`Nuski::desktop`** | Optional system tray, notifications, desktop URL/file opening, and asynchronous D-Bus sessions |
| **`Nuski::gpu`** | Single-draw-call SDF+atlas presenters (`Vulkan` 1.1 with scissor damage & validated pipeline cache, `Metal`, `D3D12`, `HybridPresenter`) with precompiled offline SPIR-V/MSL/HLSL shaders |
| **`Nuski::ui`** | Retained `Widget` tree, collision-free 64-bit `NodeId`, immutable `SemanticSnapshot`/`SemanticDelta`, `FlexBox`, 2D CSS `GridBox`, `ContainerQueryBox`, `OverlayStack`, 3-regime `SpringSolver`, `FlipAnimator`, macro-free `nuski::ui::dsl`, `VirtualList`, `TableView`, `TreeView`, desktop/rich/text RTL controls |
| **`Nuski::agent`** | Headless `AgentClock`, NDJSON-RPC 2.0 semantic tree & actionability driver, active `runAudits()` + strictly read-only `auditPassive()` (layout, occlusion, min target size, silent truncation, scroll ownership, WCAG rendered contrast, `perf.counters`) |

### Opt-In Modules
| Target | Responsibilities |
| --- | --- |
| **`Nuski::app`** | Managed windows, shared fonts, event dispatch, accessibility, rendering and shutdown |
| **`Nuski::editing`** | UTF-8 byte selections, multi-caret edits, incremental line indexes, paged text and recoverable checkpoints |
| **`Nuski::richtext`** | Document model, layout, rich text editing, variable-height block viewports and pagination |
| **`Nuski::html`** | HTML parsing and document views |
| **`Nuski::dialogs`** | Color and font pickers |
| **`Nuski::i18n`** | 82 CLDR plural rule locales, exact `DecimalOperand` parsing, JSON translation catalogs, locale RTL detection |
| **`Nuski::a11y`** | Pure C++20 Unix-socket D-Bus wire codec + Linux AT-SPI2 bridge (zero `libdbus`), XDG Portal color scheme, Win32 UIA COM providers, macOS `NSAccessibilityElement` |
| **`Nuski::dock`** | Recursive `Split`/`Tabs` `DockWorkspace`, live drag-drop zones, transactional `Widget::take()` transfers, tear-off hooks, versioned JSON persistence |
| **`Nuski::canvas`** | `Canvas2D` vector paths/gradients/clips, M4/LTTB real-time `ChartView`, pure C++20 QOI & Baseline JPEG codecs |
| **`Nuski::pdf`** | Pure C++20 Vector PDF 1.4 export (`PdfWriter` implementing `gfx::VectorSink`, vector paths, gradients, text, Flate streams) |
| **`Nuski::devtools`** | Live F12 `DevToolsInspector` overlay HUD (Semantic Tree, Contrast Audits, Live Perf Counters) ignored by host layout/hit-testing |
| **`Nuski::store`** | Durable CRC32C write-ahead log (WAL), copy-on-write MVCC snapshots, prefix scans, reactive cross-loop `watchPrefix` live queries |
| **`Nuski::net`** | Non-blocking `EventLoop`-integrated HTTP/1.1 client, full-duplex RFC 6455 WebSocket client, pluggable TLS stream transport |
| **`Nuski::audio`** | Pure C++20 WAV decoder, 32-voice 4-bus lock-free SPSC software mixer with pitch/pan/anti-click ramps/soft limiter, deterministic headless `renderFrames()`, and runtime-loaded Linux Pulse/ALSA, Win32, and macOS CoreAudio backends |
| **`Nuski::holo`** | Pure C++20 SIMD-accelerated (AVX2/NEON/SWAR) scientific & 3D/2.5D/geospatial instrument engine (`HoloFb` + half-res Z-buffer, analytical SDF/AA primitives, 3D parametric meshes, geological cutaway heightfields, planetary spheres & translucent rings, 6-projection `HoloGeo`, 12 MiB LRU `BackdropCache`, P31 afterglow + 2.5× optical loupe, and read-fence-safe streaming `HoloViewport`) |

### Strict Runtime Dependency Contract (Linux)

```text
DT_NEEDED (readelf -d):   libstdc++.so.6 · libm.so.6 · libgcc_s.so.1 · libc.so.6
Runtime dlopen allowlist: libwayland-client.so.0 · libxcb.so.1 · libxkbcommon.so.0 · libvulkan.so.1 · libpulse-simple.so.0 · libasound.so.2
```

Zero `libdbus`, zero `libxkbcommon-x11`, zero `HarfBuzz`, zero `FreeType`, zero `ICU`, zero `Skia`, zero `SQLite`, zero `OpenSSL`.

---

## Pure C++20 Declarative UI (Zero MOC, Zero QML)

Build reactive, accessible, GPU-accelerated interfaces with standard C++20 — full IDE autocompletion, compile-time type checking, and lifetime-safe bindings:

```cpp
#include <nuski/core/reactive.h>
#include <nuski/ui/dsl.h>

using namespace nuski;
using namespace nuski::ui;

Observable<int> count(0);
Observable<bool> liveMode(true);
auto status = makeComputed([&] {
    return "Frames processed: " + std::to_string(count.get());
}, count);

auto root = dsl::col(
    dsl::label("Nuski Control Deck", 20.0f).id("deck/title"),
    dsl::label().id("deck/status").bind(status),
    dsl::grid(
        {GridTrack::fr(1.0f), GridTrack::minMax(140.0f, 1.0f, true)},
        dsl::toggle("Live Telemetry").id("deck/live").bind(liveMode),
        dsl::button("Step Frame", ButtonVariant::Primary)
            .id("deck/step")
            .onClick([&] { count.set(count.get() + 1); })
    ).gap(12.0f)
).id("deck/root").gap(10.0f).padding(16.0f).build();
```

---

## Desktop buttons

Use `dsl::button("Save", ButtonVariant::Primary)` for the main action and `dsl::button("Cancel")` for the default tonal style. Chain `.buttonSize(ButtonSize::Compact)` for a 30 px toolbar or settings row. The [button guide](docs/buttons.md) covers all six styles, tool buttons, toggles, menus, split actions, loading and destructive confirmations.

## Build, Showcase & Verification

Presets are defined in [CMakePresets.json](CMakePresets.json) (`debug`, `release`, `native`, `sanitize`).

### Run the quality checks

The [testing guide](docs/testing.md) covers prerequisites, focused CTest runs, the local pre-push hook and the GitHub check.

```sh
python3 -m venv build/lint-venv
build/lint-venv/bin/python -m pip install -r requirements-lint.txt
python3 scripts/quality.py quick
python3 scripts/quality.py smoke
python3 scripts/quality.py all
```

Release maintainers use `scripts/sign_sdk.py` for detached signatures and `scripts/run_clean_machine_verify.py` to test SDK relocation and consumer builds in an isolated Linux container. See [release artifact checks](docs/testing.md#release-artifact-checks).

### Release LTO Build, Showcase & Benchmarks

```sh
cmake --preset release
cmake --build --preset release --parallel 6

# Launch the settings app or run its keyboard, preview and close checks
./build/release/nuski_settings
./build/release/nuski_settings --headless-audit

# Launch the Apex workbench (press F12 for live DevTools HUD)
./build/release/nuski_gallery_apex

# Headless audit + Vector PDF 1.4 export verification
./build/release/nuski_gallery_apex --headless-audit --export-pdf build/nuski_apex.pdf

# Open the Buttons tab in the core Gallery or run its 432-case audit matrix
./build/release/nuski_gallery
./build/release/nuski_gallery --audit-matrix

# Run the full Release LTO benchmark suite (JSON output)
./build/release/bench_nuski
```

### Binary Size Reference (Release LTO, Stripped)

These measurements use Linux x86_64 with GCC 16.2.1, Release LTO and GNU `strip`. The figures cover executables only. Compiler versions and build flags affect sizes. The [Linux runtime check](docs/testing.md) records raw byte counts in `binary-sizes.json`. Only the first row has a hard ceiling of 1.5 MiB.

| Executable | Linked Scope | Unstripped | Stripped |
| --- | --- | ---: | ---: |
| **`nuski_minimal`** | Headless label and button using `Nuski::ui` and `Nuski::gpu` | 1.21 MiB | **1.01 MiB** |
| **`nuski_managed_minimal`** | Label and button using `Nuski::app` with a native entry point and a headless test mode | 2.08 MiB | **1.73 MiB** |
| **`nuski_settings`** | Managed windows, native accessibility, dialogs, preview and headless auditing | 2.45 MiB | **2.05 MiB** |
| **`nuski_gallery`** | Widget gallery, GPU presentation and auditing | 3.70 MiB | **3.04 MiB** |
| **`nuski_gallery_apex`** | Workbench with docking, canvas, PDF, storage, networking and developer tools | 3.55 MiB | **2.94 MiB** |

---

## Licensing & Pricing

**Copyright (c) 2026 Cyber System Technologies LLC**

Nuski is **dual-licensed** under **GNU GPLv3 (`GPL-3.0-only`)** and the **Nuski Commercial License (`LicenseRef-Nuski-Commercial`)**. *This section is a non-binding summary; all commercial orders are governed strictly by [legal/COMMERCIAL-EULA.md](legal/COMMERCIAL-EULA.md).*

- **Open-Source Track (`GPL-3.0-only`) — $0:** Evaluate Nuski privately or distribute GPLv3-compliant applications (free or paid) with full access to all modules. See [LICENSE](LICENSE).
- **Commercial Track (`LicenseRef-Nuski-Commercial`):** Distribute closed-source / proprietary applications incorporating `Nuski::*` without GPLv3 copyleft obligations — zero known runtime DRM or telemetry, zero royalties, explicit narrow patent license (EULA §3) across all paid tiers, and AI assistants / CI runners never consume Developer seats. Annual tiers are **1-year prepaid terms that do not auto-renew by default**.

| Tier | Price (USD) | Eligibility | Covered Versions & Deliverables |
| --- | ---: | --- | --- |
| **Community** | **$0** | GPLv3-compliant use & distribution | All modules (`GPL-3.0-only`) |
| **Founding Indie** | **$100** one-time | 1 natural person (or their 1-person LLC), `< $200k` business revenue (unrelated W-2 excluded) | Perpetual for **all generally available `0.x` & `1.x` releases** (non-assignable) |
| **Studio** | **$700 / year** | 1 named legal entity, up to 5 Developers, `< $2M` revenue | Releases **on/before purchase + during paid term**, with perpetual fallback |
| **Business** | **$2,500 / year** | 1 named legal entity, up to 20 Developers, `< $10M` revenue | Studio + formal B2B invoice & **Commercial License Entitlement Certificate** |
| **Enterprise** | **From $10,000 / year** | Larger orgs, Affiliates, or OEM/SDK scope | Custom MSA, PO/wire, W-9/notice packet, optional capped indemnity & LTS/SLA |

- **Self-serve checkout (Stripe):** [https://kuzki.com/nuski/license](https://kuzki.com/nuski/license)
- **Commercial summary & binding EULA:** [COMMERCIAL-LICENSE.md](COMMERCIAL-LICENSE.md) · [legal/COMMERCIAL-EULA.md](legal/COMMERCIAL-EULA.md) · Enterprise inquiries: `licensing@kuzki.com`
- **Starter & DX carve-outs:** `examples/minimal_starter/**` and README/doc code snippets are `MIT-0`, and standalone DX tooling (`scripts/nuski_api.py`, `scripts/nuski_mcp.py`, `scripts/nuski_scaffold.py`, `scripts/verify_sdk.py`) is `MIT`. See [LICENSING.md](LICENSING.md) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

> **As-Is & No Active Support Commitment:** Community and self-serve Commercial licenses (Founding Indie, Studio, Business) are provided **"AS IS"**, without warranty of any kind and with no guaranteed support, response time, or SLA (subject to mandatory consumer law where applicable). Optional paid maintenance and SLAs are contracted separately for Enterprise customers — see [SUPPORT.md](SUPPORT.md).

## Contributing

External pull requests are **welcome**! Because Nuski is dual-licensed, PRs require signing [ICLA v1.0](CLA.md) (plus [CCLA v1.0](CORPORATE-CLA.md) for employer-owned work). You retain copyright, and Section 5 of the CLA commits Cyber System Technologies LLC to publish accepted framework contributions included in general releases under `GPL-3.0-only`. At the Company's sole discretion, eligible individual contributors landing non-trivial technical PRs may be awarded a complimentary personal Founding Indie license. See [CONTRIBUTING.md](CONTRIBUTING.md).
