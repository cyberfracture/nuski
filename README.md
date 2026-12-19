<div align="center">

<img src="docs/assets/nuski-icon.jpg" alt="Nuski Icon" width="128" height="128" />

# NUSKI

**The Zero-Dependency, GPU-First C++20 Native Desktop Application & UI Framework**

*Sub-millisecond 1080p rendering · Single-binary deployment · Zero MOC · Zero QML/JS VM · Zero 3rd-party libraries*

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?style=for-the-badge&logo=cplusplus&logoColor=white" alt="C++20" />
  <img src="https://img.shields.io/badge/3rd--Party%20Deps-0%20Libraries-00E5FF?style=for-the-badge&labelColor=0F172A" alt="Zero Dependencies" />
  <img src="https://img.shields.io/badge/Minimal%20Binary-777%20KiB-10B981?style=for-the-badge&labelColor=0F172A" alt="Minimal Binary 777 KiB" />
  <img src="https://img.shields.io/badge/Full%20Stack-2.1%20MiB-06B6D4?style=for-the-badge&labelColor=0F172A" alt="Full Stack 2.1 MiB" />
</p>

<p align="center">
  <img src="https://img.shields.io/badge/1080p%20CPU-2%2C097%20FPS-8B5CF6?style=flat-square&labelColor=0F172A" alt="1080p CPU 2097 FPS" />
  <img src="https://img.shields.io/badge/5%25%20Damage-11%2C221%20FPS-0EA5E9?style=flat-square&labelColor=0F172A" alt="5% Damage 11221 FPS" />
  <img src="https://img.shields.io/badge/100K%20List-41%2C380%20FPS-10B981?style=flat-square&labelColor=0F172A" alt="100K List 41380 FPS" />
  <img src="https://img.shields.io/badge/CTest%20Sanitize-30%2F30%20Passing-22C55E?style=flat-square&labelColor=0F172A" alt="30/30 CTest Passing" />
  <img src="https://img.shields.io/badge/Complexity-Max%20CCN%2010%20(0%20Violations)-3B82F6?style=flat-square&labelColor=0F172A" alt="Max CCN 10" />
  <img src="https://img.shields.io/badge/Platforms-Linux%20%C2%B7%20Windows%20%C2%B7%20macOS-334155?style=flat-square&labelColor=0F172A" alt="Linux Windows macOS" />
  <img src="https://img.shields.io/badge/License-Proprietary-EF4444?style=flat-square&labelColor=0F172A" alt="Proprietary License" />
</p>

<br />

<img src="docs/assets/nuski-hero.jpg" alt="Nuski — Zero-Dependency C++20 Native UI Framework" width="100%" />

</div>

---

## Why Nuski?

Modern desktop frameworks force an ugly compromise: ship **50–150+ MB** of Qt/Electron runtimes, meta-object preprocessors (`moc`), embedded JavaScript engines, and dozens of third-party C libraries (`ICU`, `HarfBuzz`, `FreeType`, `Skia`, `OpenSSL`, `SQLite`, `libdbus`) — or give up rich layout, complex scripts, accessibility, vector export, and developer ergonomics.

**Nuski refuses that trade-off.** Every single subsystem — from the 1-draw-call Vulkan/Metal/D3D12 SDF renderer and AVX2 software rasterizer to the OpenType/BiDi text shaper, pure C++20 D-Bus AT-SPI2/UIA/Cocoa accessibility bridges, recursive IDE docking workspace, 2D CSS Grid, spring/FLIP animation engine, Canvas2D/charts/vector PDF 1.4 writer, durable CRC32C WAL store, async HTTP/WebSocket/TLS stack, and built-in F12 DevTools HUD — is engineered from first principles in **pure standard C++20** with **zero third-party libraries**.

- **Tiny, self-contained binaries**: **777 KiB** stripped for a full native GPU+UI app (`nuski_minimal`), **2.1 MiB** stripped for the entire 14-module flagship workbench (`nuski_gallery_apex`).
- **Bit-exact rendering across CPU & GPU**: identical 256-entry stem-darkening LUT and SDF coverage math across scalar, SSE2, AVX2, NEON, Vulkan 1.1, Metal, and Direct3D 12.
- **Built for both humans and autonomous agents**: native F12 live inspector HUD, strictly read-only passive audits, and deterministic NDJSON-RPC 2.0 automation with zero-flakiness headless virtual clocks.
- **Relentless engineering discipline**: **0 compiler warnings** (`-Wall -Wextra -Wpedantic`, `/W4`), **30/30 ASan + UBSan + LSan suites passing** (including live hardware Vulkan parity and 288/288 theme/DPI/viewport audit matrix), and **6,358 functions verified at cyclomatic complexity ≤ 10 (0 violations)**.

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
| **Minimal App Footprint (Stripped)** | **777 KiB** single static binary (`nuski_minimal`) | **50–150+ MiB** with Qt shared libs, plugins & ICU data |
| **Full Workbench Footprint (Stripped)** | **2.1 MiB** (`nuski_gallery_apex` — all 14 modules linked) | **120–250+ MiB** (Widgets/Quick + Charts + PDF + WebSockets + SQL) |
| **Third-Party Libraries** | **0** (`DT_NEEDED`: `libstdc++`, `libm`, `libgcc_s`, `libc` only) | **20+** (`ICU`, `HarfBuzz`, `FreeType`, `OpenSSL`, `PCRE2`, `SQLite`, `libdbus`, ...) |
| **Language & Build Pipeline** | **Pure standard C++20** — zero `moc`, zero QML/JS VM, zero custom codegen | Requires `moc` / `rcc` / `uic` codegen + QML/JS runtime for modern UIs |
| **Declarative UI Ergonomics** | Macro-free **`nuski::ui::dsl`** (`dsl::col`, `dsl::grid`, `dsl::forEach` keyed reconciliation, lifetime-safe two-way reactive bindings) | Separate QML scripting language + C++/JS bridge boundary |
| **Reactive Dataflow** | O(n + D) depth-bucket `thread_local` `ReactiveScheduler` + `Observable<T>` / `Computed<T>` / `ReactiveBatch` (10k diamond nodes in **6.4 ms**) | Dynamic meta-object signals/slots or QML property bindings |
| **GPU Rendering Pipeline** | **Single-draw-call SDF + atlas** across Vulkan 1.1 (with scissor damage & validated pipeline cache), Metal, and Direct3D 12 | Multi-pass RHI / Qt Quick Scene Graph or QPainter backing store |
| **CPU Fallback & Determinism** | Tile-binned 64×64 dirty-damage **AVX2 / SSE2 / NEON** rasterizer — **2,097 FPS** full 1080p, **11,221 FPS** at 5% damage, bit-exact across SIMD tiers | `QRasterPaintEngine` (single-threaded CPU rasterizer) |
| **Typography & World Scripts** | Built-in TTF/TTC/CFF/Variable (`fvar`/`avar`/`gvar`) & Color (`COLRv0`/`CBDT`/`sbix`) fonts, UAX #9 BiDi, UAX #14 line break, UAX #29 graphemes, OpenType GSUB/GPOS, Arabic/Indic/Thai shaping | Delegates to external `HarfBuzz` + `FreeType` + `ICU` |
| **Internationalization (`i18n`)** | Opt-in `Nuski::i18n` with **82 CLDR plural rule locales**, exact `DecimalOperand` parsing, and JSON catalogs — **0 ICU dependency** | External `lupdate`/`lrelease` `.qm` workflow + ICU runtime |
| **Native Accessibility** | Opt-in `Nuski::a11y`: **pure C++20 Unix-socket D-Bus wire codec + Linux AT-SPI2 (zero `libdbus`)**, hand-written Win32 UIA COM providers, macOS `NSAccessibilityElement` | External `libdbus` + platform accessibility plugin DLLs |
| **Layout & Motion** | Full **2D CSS Grid** (`MinMax`, spans, named areas, RTL), non-cyclic **Container Queries**, analytical **3-regime Springs**, and reentrancy-safe **FLIP** transitions | `QGridLayout` / `QBoxLayout` or QML anchors + basic easing animations |
| **IDE Docking & Multi-Window** | Opt-in `Nuski::dock` recursive `Split`/`Tabs` `DockWorkspace` with live drag-drop & versioned JSON persistence; native `xdg_popup`/XCB/Win32/Cocoa popups | `QDockWidget` (rigid outer dock areas; commercial/3rd-party libs needed for full IDE docking) |
| **2D Vector, Charts & PDF** | Opt-in `Nuski::canvas` (`Canvas2D`, TinySVG `<clipPath>`, 100k-pt M4/LTTB `ChartView` at **478 FPS**, QOI & Baseline JPEG) + `Nuski::pdf` (**Vector PDF 1.4**) | Separate add-on modules (`QtCharts`/`QtGraphs`, `QtSvg`, `QtPdf`) |
| **Embedded Store & Networking** | Opt-in `Nuski::store` (durable **CRC32C WAL + COW MVCC + reactive live queries**) + `Nuski::net` (non-blocking HTTP/1.1, full-duplex WebSocket, OS-native TLS) | `QtSql` (requires SQLite/DB drivers) + `QtNetwork` (OpenSSL plugin) |
| **Live DevTools & Automated QA** | Built-in **F12 `DevToolsInspector` HUD** (Tree/Contrast/Perf), **strictly read-only `auditPassive()`**, WCAG rendered-pixel contrast auditor, headless virtual-clock **NDJSON-RPC 2.0** | External GammaRay / Squish / manual screenshot tests |
| **Code Quality & Maintainability** | **6,358 functions, max cyclomatic complexity 10 (0 violations)**, 100% ASan + UBSan + LSan clean | Multi-million-line legacy codebase with complex macro internals |

---

## Verified Release LTO Benchmarks

Measured on idle CPU with `./build/release/bench_nuski` (`-O3 -flto`, 8-thread `ThreadPool` where noted, 25 iterations p50):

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

Nuski is strictly organized into **acyclic static CMake libraries** — applications link only what they actually use, keeping minimal builds under **800 KiB** while letting flagship apps opt into every power module.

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
    agent --> ui
    ui --> gfx
    ui --> win
    gpu --> gfx
    gpu --> win
    gfx --> core
    win --> core
```

### Core Modules
| Target | Responsibilities |
| --- | --- |
| **`Nuski::core`** | `Signal`/`WeakRef`, O(n+D) `thread_local` `ReactiveScheduler` (`Observable`/`Computed`/`ReactiveBatch`), `EventLoop` + `ReadinessSource`, `ThreadPool`, sorted-key `JsonValue`, `Url`, NFA `Regex`, durable `AtomicFile`/`fsyncDir`/`FileLock`/`FileWatcher`, IPC, `Process`, `CliParser`, `ThemeTokens` |
| **`Nuski::gfx`** | 64-byte `DrawPrim` + `ClipRect` POD scene, `DamageTracker`, isolated AVX2/SSE2/NEON `SoftwareBackend`, shared `sdf_common.h`, TTF/TTC/CFF/Variable/Color fonts, UAX #9 BiDi, UAX #14 line break, UAX #29 graphemes, OpenType GSUB/GPOS/Arabic/Indic/Thai shaper, Skyline atlas, PNG/TinySVG, `VectorSink` |
| **`Nuski::window`** | Shared per-loop Display/Session (`Wayland` + `xdg_popup`, `XCB`, `Win32`, `Cocoa`, `Headless`), generation-checked `WindowManager`, IME, clipboard, `SoftwarePresenter` |
| **`Nuski::gpu`** | Single-draw-call SDF+atlas presenters (`Vulkan` 1.1 with scissor damage & validated pipeline cache, `Metal`, `D3D12`, `HybridPresenter`) with precompiled offline SPIR-V/MSL/HLSL shaders |
| **`Nuski::ui`** | Retained `Widget` tree, collision-free 64-bit `NodeId`, immutable `SemanticSnapshot`/`SemanticDelta`, `FlexBox`, 2D CSS `GridBox`, `ContainerQueryBox`, `OverlayStack`, 3-regime `SpringSolver`, `FlipAnimator`, macro-free `nuski::ui::dsl`, `VirtualList`, `TableView`, `TreeView`, desktop/rich/text RTL controls |
| **`Nuski::agent`** | Headless `AgentClock`, NDJSON-RPC 2.0 semantic tree & actionability driver, active `runAudits()` + strictly read-only `auditPassive()` (layout, occlusion, min target size, silent truncation, scroll ownership, WCAG rendered contrast, `perf.counters`) |

### Opt-In Modules
| Target | Responsibilities |
| --- | --- |
| **`Nuski::i18n`** | 82 CLDR plural rule locales, exact `DecimalOperand` parsing, JSON translation catalogs, locale RTL detection |
| **`Nuski::a11y`** | Pure C++20 Unix-socket D-Bus wire codec + Linux AT-SPI2 bridge (zero `libdbus`), XDG Portal color scheme, Win32 UIA COM providers, macOS `NSAccessibilityElement` |
| **`Nuski::dock`** | Recursive `Split`/`Tabs` `DockWorkspace`, live drag-drop zones, transactional `Widget::take()` transfers, tear-off hooks, versioned JSON persistence |
| **`Nuski::canvas`** | `Canvas2D` vector paths/gradients/clips, M4/LTTB real-time `ChartView`, pure C++20 QOI & Baseline JPEG codecs |
| **`Nuski::pdf`** | Pure C++20 Vector PDF 1.4 export (`PdfWriter` implementing `gfx::VectorSink`, vector paths, gradients, text, Flate streams) |
| **`Nuski::devtools`** | Live F12 `DevToolsInspector` overlay HUD (Semantic Tree, Contrast Audits, Live Perf Counters) ignored by host layout/hit-testing |
| **`Nuski::store`** | Durable CRC32C write-ahead log (WAL), copy-on-write MVCC snapshots, prefix scans, reactive cross-loop `watchPrefix` live queries |
| **`Nuski::net`** | Non-blocking `EventLoop`-integrated HTTP/1.1 client, full-duplex RFC 6455 WebSocket client, OS-native TLS transport |

### Strict Runtime Dependency Contract (Linux)

```text
DT_NEEDED (readelf -d):   libstdc++.so.6 · libm.so.6 · libgcc_s.so.1 · libc.so.6
Runtime dlopen allowlist: libwayland-client.so.0 · libxcb.so.1 · libxkbcommon.so.0 · libvulkan.so.1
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

## Build, Showcase & Verification

Presets are defined in [CMakePresets.json](CMakePresets.json) (`debug`, `release`, `native`, `sanitize`).

### Sanitize Build, Complexity Lint & Full 30-Suite CTest

```sh
cmake --preset sanitize
cmake --build --preset sanitize --parallel 6
cmake --build --preset sanitize --target complexity-lint
ctest --preset sanitize --output-on-failure
```

### Release LTO Build, Showcase & Benchmarks

```sh
cmake --preset release
cmake --build --preset release --parallel 6

# Launch the full 14-module Apex workbench (press F12 for live DevTools HUD)
./build/release/nuski_gallery_apex

# Headless audit + Vector PDF 1.4 export verification
./build/release/nuski_gallery_apex --headless-audit --export-pdf /tmp/nuski_apex.pdf

# Launch the core Gallery or run the 288-combo theme/DPI/viewport audit matrix
./build/release/nuski_gallery --audit-matrix

# Run the full Release LTO benchmark suite (JSON output)
./build/release/bench_nuski
```

### Binary Size Reference (Release LTO, Stripped)

| Executable | Linked Scope | Unstripped | Stripped |
| --- | --- | ---: | ---: |
| **`nuski_minimal`** | `Nuski::ui` + `Nuski::gpu` minimal native app | 931 KiB | **777 KiB** |
| **`nuski_gallery`** | Core widget gallery + `Nuski::gpu` + `Nuski::agent` | 2.4 MiB | **2.0 MiB** |
| **`nuski_gallery_apex`** | All 14 modules (`ui`, `gpu`, `agent`, `i18n`, `a11y`, `dock`, `canvas`, `pdf`, `devtools`, `store`, `net`) | 2.5 MiB | **2.1 MiB** |

---

## License

**Proprietary — All Rights Reserved.** No permission is granted to any person or entity to use, copy, modify, or distribute this software without prior express written permission from the copyright holder. See [LICENSE](LICENSE).
