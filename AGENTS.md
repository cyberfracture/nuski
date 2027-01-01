# Nuski Agent Guide

Nuski is a zero-dependency, GPU-first, pure standard C++20 native desktop application and UI framework (**Copyright (c) 2026 Cyber System Technologies LLC**). Always verify exact symbol names, signatures, fields, and signals before writing code using `scripts/nuski_api.py` against `docs/nuski_api_spec.json`.

> **Quick navigation:** For external AI agents consuming Nuski to build apps, start with [llms.txt](llms.txt) and [docs/agent-quickstart.md](docs/agent-quickstart.md).

## Licensing & Provenance Rules

- **Framework code (`include/nuski/**`, `src/**`, `tests/**`):** Dual-licensed `GPL-3.0-only OR LicenseRef-Nuski-Commercial` (never label Nuski as MIT/Apache). See [LICENSE](LICENSE), [LICENSING.md](LICENSING.md), and [COMMERCIAL-LICENSE.md](COMMERCIAL-LICENSE.md).
- **Starter templates (`examples/minimal_starter/**`):** `MIT-0` (`SPDX-License-Identifier: MIT-0`).
- **Standalone Python DX scripts (`scripts/nuski_api.py`, `scripts/nuski_mcp.py`, `scripts/nuski_scaffold.py`):** `MIT`.
- **SPDX & hygiene gate:** Run `python3 scripts/check_licenses.py` whenever adding or modifying headers, sources, templates, or scripts. All external PRs require [CLA.md](CLA.md) / [CORPORATE-CLA.md](CORPORATE-CLA.md) and AI disclosure per [CONTRIBUTING.md](CONTRIBUTING.md).

## Non-Negotiable Invariants

- **Zero third-party C++ libraries**: Pure standard C++20 only — zero `moc`, zero QML/JS VM, zero custom app codegen, zero external C/C++ deps (`HarfBuzz`, `FreeType`, `ICU`, `Skia`, `OpenSSL`, `SQLite`, `libdbus`, etc.).
- **Strict Linux runtime contract**:
  - `DT_NEEDED` allowlist (`readelf -d`): `libstdc++.so.6`, `libm.so.6`, `libgcc_s.so.1`, `libc.so.6`.
  - Runtime `dlopen` allowlist: `libwayland-client.so.0`, `libxcb.so.1`, `libxkbcommon.so.0`, `libvulkan.so.1`, `libpulse-simple.so.0`, `libasound.so.2`.
- **Cyclomatic complexity <= 10**: Every function across `include/`, `src/`, `tests/`, `scripts/`, and `examples/settings/` (C++, ObjC++, and Python) must have cyclomatic complexity `<= 10` under `lizard==1.24.1` (`scripts/lint_complexity.py`, zero exemptions).
- **Zero compiler warnings & sanitizer clean**: Clean under `-Wall -Wextra -Wpedantic` (GCC/Clang) and `/W4 /utf-8 /permissive-` (MSVC); 100% ASan + UBSan + LSan clean under the `sanitize` preset.
- **Minimal binary size budget**: `nuski_minimal` stripped Release LTO binary must stay `<= 1.5 MiB` (see the Linux Release `binary-sizes.json` report). Do not add unnecessary virtuals or heavy includes to `include/nuski/ui/widget.h`.
- **Pure Python 3 stdlib tooling**: Scripts in `scripts/` must use Python 3 standard library only (zero pip packages).
- **API spec parity**: After any public header change in `include/nuski/`, regenerate `docs/nuski_api_spec.json` and ensure `scripts/check_api_spec.py` exits 0.

## CMake Targets (`Nuski::*`)

All targets are acyclic static libraries (`Nuski::window` falls back to `INTERFACE` if sources are absent). Link only what you need.

| Target | Header Prefix | Public Link Deps | Scope |
| --- | --- | --- | --- |
| `Nuski::core` | `nuski/core/` | Platform OS libs (`pthread`, `dl`, `m` / Win32 / Foundation) | `Signal`, `ScopedConnection`, `WeakAnchor`, `WeakRef`, `Observable`, `Computed`, `ReactiveBatch`, `EventLoop`, `HeadlessEventLoop`, `ThreadPool`, `JsonValue`, `Url`, `Regex`, `AtomicFile`, `FileLock`, `SingleInstance`, `FileWatcher`, `LocalServer`/`LocalSocket` (`ReceiveStatus`/`ReceiveResult`, same-UID peer check), `Process`, `CliParser`, `ThemeTokens` |
| `Nuski::gfx` | `nuski/gfx/` | `Nuski::core` | `DrawList`, `DrawPrim`, `Painter`, `SkylineAtlas`, `DamageTracker`, `SoftwareBackend`, `FontFace`, `FontCollection`, `TextLayout`, BiDi/LineBreak/OpenType shaping, PNG/TinySVG, `VectorSink` |
| `Nuski::window` | `nuski/window/` | `Nuski::core`, `Nuski::gfx` | `Window`, `WindowManager`, `Presenter`, `SoftwarePresenter`, `InputEvent`, `PlatformEvent`, Wayland/XCB/Win32/Cocoa/Headless surfaces |
| `Nuski::desktop` | `nuski/desktop/` | `Nuski::core`, `Nuski::gfx` | `SystemTrayIcon`, `DesktopNotification`, `DbusSession`, `openExternal` |
| `Nuski::gpu` | `nuski/gpu/` | `Nuski::gfx`, `Nuski::window` | `HybridPresenter`, `createPresenter`, `createGpuPresenter`, `queryGpuInfo`, Vulkan/Metal/D3D12 SDF+atlas presenters |
| `Nuski::ui` | `nuski/ui/` | `Nuski::gfx`, `Nuski::window` | `Widget`, `UiContext`, `FlexBox`, `GridBox`, `ContainerQueryBox`, `StackBox`, `OverlayStack`, `ScrollArea`, `Animator`, `SpringSolver`, `FlipAnimator`, `nuski::ui::dsl`, `ToolbarButton`, controls, `VirtualList`, `TableView`, `TreeView`, `SemanticSnapshot` |
| `Nuski::agent` | `nuski/agent/` | `Nuski::ui`, `Nuski::gfx` | `AgentBridge` (NDJSON-RPC 2.0 v2: `tree.snapshot`/`tree.diff`/`node.inspect`/`agent.act`/`frame.capture`/`frame.diff`/`audit.sweep`), `LiveAgentSession`, `AgentHarness`, `TraceRunner`, `visual_diff` (SoM `<= 24`, pixel masking, LRU checkpoints), `runAudits`, `auditPassive`, `runAuditSweep`, `AuditOptions`, `AuditReport`, `AuditViolation`, `FrameStats` |
| `Nuski::i18n` | `nuski/i18n/` | `Nuski::core` | `MessageCatalog`, `DecimalOperand`, `FormatArg`, `pluralCardinal`, `pluralOrdinal`, `localeIsRtl`, `formatTemplate` |
| `Nuski::a11y` | `nuski/a11y/` | `Nuski::ui`, `Nuski::core` | `PlatformA11y`, `AtspiBridge` (pure C++20 D-Bus wire codec), `UiaBridge`, `NsBridge` |
| `Nuski::dock` | `nuski/dock/` | `Nuski::ui`, `Nuski::window` | `DockWorkspace`, `DockNode`, `DockSplit`, `DockTabs`, `DockZone`, layout JSON persistence |
| `Nuski::canvas` | `nuski/canvas/` | `Nuski::ui`, `Nuski::gfx` | `Canvas2D`, `CanvasWidget`, `ChartView`, `m4`, `lttb`, `encodeQoi`, `decodeQoi`, `decodeJpeg` |
| `Nuski::pdf` | `nuski/pdf/` | `Nuski::gfx`, `Nuski::core` | `PdfDocument` (`PdfWriter` alias), `PdfOptions`, `PdfMetadata`, `zlibCompress`, `zlibDecompress` |
| `Nuski::devtools` | `nuski/devtools/` | `Nuski::agent`, `Nuski::ui` | `DevToolsInspector` (F12 live HUD, `isDevToolsOverlay = true`), `FrameProfiler`, `FrameSample` |
| `Nuski::store` | `nuski/store/` | `Nuski::core` | `Store`, `Snapshot`, `Transaction`, `StoreEntry`, `crc32c`, reactive `watchPrefix`/`watchJsonPrefix` |
| `Nuski::app` | `nuski/app/` | `Nuski::ui`, `Nuski::gpu`, `Nuski::a11y` | `Application`, `WindowSession`, `FrameReport`, `defaultWindowConfig` |
| `Nuski::editing` | `nuski/editing/` | `Nuski::core` | `Selection`, `plan`, `Lines`, `transformLines`, `PieceBuffer`, `TextPage`, `Checkpoint` |
| `Nuski::richtext` | `nuski/richtext/` | `Nuski::ui`, `Nuski::gfx`, `Nuski::pdf` | Document layout, editing and pagination |
| `Nuski::html` | `nuski/html/` | `Nuski::richtext`, `Nuski::core` | HTML parsing and document views |
| `Nuski::dialogs` | `nuski/dialogs/` | `Nuski::ui` | `PreferencesDialog`, `FilePickerDialog`, color and font pickers, `appearance::Library`, `appearance::gallery` |
| `Nuski::net` | `nuski/net/` | `Nuski::core` | `Client`, `Transport`, `Request`, `Response`, `Limits`, non-blocking HTTP/1.1 & WebSocket |
| `Nuski::audio` | `nuski/audio/` | `Nuski::core` | `AudioClip`, `decodeWav`, `loadWavFile`, `AudioMixer` (32-voice 4-bus lock-free SPSC mixer), `AudioEngine` (Pulse/ALSA/Win32/CoreAudio/Null) |
| `Nuski::holo` | `nuski/holo/` | `Nuski::ui`, `Nuski::gfx` | `HoloFb` (SIMD AVX2/NEON/SWAR RGBA8 + half-res Z-buf, SDF/AA lines/rings/arcs/micro-font), `BackdropCache`, `HoloPostFx` (afterglow, scanlines, 2.5× loupe), `HoloMesh3D`, `Stage25D`, `renderHeightfield3D`, `HoloGeo` (6 projections), `HoloViewport` |

## Key API Conventions (vs. Qt / HTML)

- **`Label` paints `accessibleName`**: `Label` has no `setText()` method. Pass initial text to `Label(text, size, secondary)` / `dsl::label(text)` and update `label.accessibleName = ...` directly (same for `Button` captions).
- **Own subscriptions with `Widget::keep(...)`**: `Signal::connect(...)`, `Observable::subscribe(...)`, and `bindObservable(...)` return `[[nodiscard]] ScopedConnection` (disconnects on destruction). Store connections on the target widget via `widget.keep(conn)` so lifetimes stay coupled; always pass `WeakRef<W>(widget)` when binding across objects.
- **`OverlayStack` must wrap modal/popup trees**: `ModalDialog`, `ConfirmDialog`, `PopupMenu`, `ComboBox`, and `CommandPalette` look up `OverlayStack::ancestor(widget)`. Make `OverlayStack` the root container whenever overlays or menus are used.
- **`GridTrack::minMax(minPx, maxFrOrPx, maxIsFr)`**: The third bool selects whether the upper bound is fractional (`true` = `fr`) or pixels (`false` = `px`). Helpers: `GridTrack::fixed(px)`, `GridTrack::automatic()`, `GridTrack::fr(units)`, `GridTrack::minMax(...)` (`MinMax` alias).
- **`UiContext::RenderFrame` (PascalCase)**: Frame layout, painting, and `SemanticSnapshot` synchronization run via `ctx.RenderFrame(root, drawList, width, height, scale)`.
- **Logical vs. physical pixels**: Widget `bounds`, `preferred`, `minSize`, `maxSize`, font sizes, and pointer coordinates are logical pixels. `Canvas2D`, `SoftwareBackend`, and `Presenter` operate in physical pixels (`logical * scale`).
- **Deferred teardown in handlers**: Never erase a widget synchronously inside its own event or signal handler — call `ctx.destroyLater(widget)` and let `flushDeferred()` clean it up safely.
- **Stable `semanticId` & public `Signal<...>` fields**: Assign stable domain paths via `w.semanticId = "pane/save"` or DSL `.id("pane/save")` (queried by `Widget::find(...)` and `AgentBridge`). Signals are plain public fields (`button.clicked`, `toggle.toggled`, `slider.valueChanged`, `lineEdit.changed`, `lineEdit.enterPressed`).
- **Privacy & sensitive data**: Mark widgets/containers carrying private user data with `w.sensitiveData = true`. `AgentBridge` enforces a non-overridable password floor (omitting password values/carets everywhere, with tombstone scrubbing after widget removal), redacts `sensitiveData` across snapshots/diffs/errors/audits, masks password & sensitive rectangles on copied capture buffers (without mutating `frameDigest()`), and confines file writes when `setArtifactRoot(...)` is set.
- **DSL compile-time guardrails**: `dsl::Builder` and all fluent `Builder&&` methods are `[[nodiscard]]`. Unsupported `.bind(...)`/`.bindTwoWay(...)`/`.onChange(...)` emit actionable `static_assert` diagnostics (`NUSKI_DSL_001`–`004`). `CheckBox`, `ToggleSwitch`, `LineEdit`, `Slider`, and `SegmentedControl` support two-way `.bind(...)`.

## Canonical C++20 Recipes

### 1. Declarative UI DSL + Two-Way Reactive Binding

```cpp
#include <nuski/core/reactive.h>
#include <nuski/ui/dsl.h>

using namespace nuski;
using namespace nuski::ui;

Observable<int> count(0);
Observable<bool> enabled(true);
auto summary = makeComputed([&] {
    return "Count: " + std::to_string(count.get());
}, count);

auto root = std::make_unique<OverlayStack>();
root->add(
    dsl::col(
        dsl::label("Dashboard", 20.0f).id("app/title"),
        dsl::label().id("app/summary").bind(summary),
        dsl::grid(
            {GridTrack::fr(1.0f), GridTrack::minMax(140.0f, 1.0f, true)},
            dsl::toggle("Enabled").id("app/enabled").bind(enabled),
            dsl::button("Increment", ButtonVariant::Primary)
                .id("app/inc")
                .onClick([&] {
                    ReactiveBatch batch;
                    count.set(count.get() + 1);
                })
        ).gap(12.0f)
    ).id("app/body").gap(10.0f).padding(16.0f).build()
);
```

### 2. Manual Reactive Binding with Lifetime Safety

```cpp
auto& status = parent.emplace<Label>("", 14.0f, true);
status.semanticId = "app/status";
status.keep(bindObservable(summary, WeakRef<Label>(status),
                           [](Label& lbl, const std::string& text) {
                               lbl.accessibleName = text;
                           }));
```

### 3. Headless Render, Passive Audit & Active Audit

```cpp
#include <nuski/agent/agent_bridge.h>
#include <nuski/agent/audits.h>
#include <nuski/gfx/software_backend.h>

nuski::gfx::DrawList drawList;
ctx.RenderFrame(*root, drawList, 1280.0f, 720.0f, 1.0f);

nuski::gfx::SoftwareBackend sw;
sw.resize(1280, 720, nuski::gfx::FramebufferFormat::RGBA8);
sw.render(drawList, ctx.glyphs.atlas, ctx.sprites.atlas);

// Strictly read-only audit (zero event dispatch or state mutation):
auto passive = nuski::agent::auditPassive(
    drawList, *ctx.semanticSnapshot(), sw.pixels(), sw.width(), sw.height(), &ctx);

// Active UI-thread audit (includes scroll-ownership probes):
auto active = nuski::agent::runAudits(*root, ctx, drawList);

// Or drive headless JSON-RPC 2.0 automation via the 5-line RAII AgentHarness:
#include <nuski/agent/test_harness.h>

nuski::agent::AgentHarness h(std::move(root), font, 1280, 720);
h.settle();
auto snap = h.snapshot({{"actionableOnly", true}});
auto receipt = h.act({{"semanticId", "app/inc"}}, "click", {{"includeDiff", true}});
auto report = h.audit({.strictSemanticIds = true, .checkDuplicateSemanticIds = true});
```

### 4. Responsive Layout Sweep, Transcript Replay & Live GUI Attachment

```cpp
#include <nuski/agent/audits.h>
#include <nuski/agent/live_session.h>
#include <nuski/agent/trace_runner.h>

// Property-based responsive sweep with +/-1 px binary width shrinking:
auto sweep = nuski::agent::runAuditSweep(*root, ctx, {.widths = {360, 480, 768, 1280}});

// Replay a recorded NDJSON-RPC 2.0 transcript with inline `expect` assertions:
auto trace = nuski::agent::replayTraceFile(bridge, "session.ndjson");

// Attach a non-blocking cross-OS agent socket to a live native EventLoop + Window:
nuski::agent::LiveAgentSession live(
    loop, *root, ctx, win,
    {.socketPath = nuski::agent::defaultAgentSocketPath("myapp"),
     .artifactRoot = artifactDir});
live.start();
```

## Agentic Tooling (MCP Server, Headless CLI & Scaffolder)

### 5-Tool Pure-Stdlib MCP Server (`scripts/nuski_mcp.py`)

Drives any headless `--agent-stdio` binary (with ASan/UBSan 64 KiB stderr crash capture & `restart`) or live `--agent-socket` app over MCP stdio:

```sh
# Headless mode (spawns binary with ASan/UBSan crash capture)
python3 scripts/nuski_mcp.py --binary ./build/sanitize/nuski_gallery_apex

# Live GUI attach mode (connects to a running LiveAgentSession socket)
python3 scripts/nuski_mcp.py --socket "$XDG_RUNTIME_DIR/nuski/apex-<pid>.sock"
```

- **5 Tools**: `nuski_observe` (`snapshot`/`diff`/`query`/`node`/`perf`/`a11y`), `nuski_act` (`act`/`waitFor`/`advanceClock`/`configureView`), `nuski_audit` (`passive`/`active`/`sweep`), `nuski_frame` (`capture` with Set-of-Mark `<= 24` & audit overlay, `checkpoint`, `diff`, `drawDiff`), and `nuski_session` (`status`/`restart`/`logs`/`traceStart`/`traceStop`).
- **4 Resources**: `nuski://docs/agents`, `nuski://api/{symbol}`, `nuski://tree/snapshot`, `nuski://session/last-crash`.

### Apex Showcase Agent CLI & Scaffolder

```sh
# Headless NDJSON-RPC stdio server, deterministic trace replay, or live GUI socket
./build/sanitize/nuski_gallery_apex --agent-stdio --artifact-root /tmp/apex-artifacts
./build/sanitize/nuski_gallery_apex --replay-trace trace.ndjson
./build/sanitize/nuski_gallery_apex --agent-socket

# Scaffold a new C++20 app or custom widget from the CI-tested starter templates
python3 scripts/nuski_scaffold.py new-app my_app --out ./my_app
python3 scripts/nuski_scaffold.py new-widget StatusCard --out ./src/widgets
```

## API Discovery, Build & Verification Commands

### Zero-Hallucination API Lookup (`scripts/nuski_api.py`)

```sh
# Look up a class, struct, enum, free function, concept, alias, or Type::member
python3 scripts/nuski_api.py --symbol Widget
python3 scripts/nuski_api.py --symbol dsl::col
python3 scripts/nuski_api.py --symbol Button::clicked
python3 scripts/nuski_api.py --symbol Label::accessibleName
python3 scripts/nuski_api.py --symbol UiContext --full

# Inspect a module, search symbols/members, or inspect signals (incl. inherited)
python3 scripts/nuski_api.py --module ui --compact
python3 scripts/nuski_api.py --search decodeJpeg
python3 scripts/nuski_api.py --signals ToggleSwitch
python3 scripts/nuski_api.py --symbol Button --json
```

### Regenerate & Verify API Spec

```sh
python3 scripts/gen_api_spec.py -o docs/nuski_api_spec.json
python3 scripts/check_api_spec.py
python3 scripts/check_licenses.py
python3 -m unittest tests/test_api_spec_tools.py tests/test_scaffold.py tests/test_nuski_mcp.py
```

### Build, Sanitize, Lint & Test

See [Testing Nuski](docs/testing.md) for setup, suite labels, CI and the optional per-clone pre-push hook. Add a focused regression test for a fix, register it in the appropriate `tests/*.cmake` fragment and include mandatory CTest names in `scripts/quality.py`.

```sh
python3 scripts/quality.py quick
python3 scripts/quality.py smoke
python3 scripts/quality.py all
```

The quality runner keeps separate warning-as-error builds in `build/quality/`. Linux CI adds `--strict` to require GPU, shader and Wayland checks. The original presets remain available for individual development builds.

```sh
# Sanitized build (ASan + UBSan + LSan), complexity lint, and full CTest suite
cmake --preset sanitize
cmake --build --preset sanitize --parallel
cmake --build --preset sanitize --target complexity-lint
ctest --preset sanitize --output-on-failure

# Release LTO build and benchmarks
cmake --preset release
cmake --build --preset release --parallel
./build/release/bench_nuski
```
