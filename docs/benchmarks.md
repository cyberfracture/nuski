# Benchmark Workbench

The [comparison runner](../scripts/benchmark.py) builds independent applications and measures callback intervals in visible windows by default. The [Metal suite](#metal-on-macos) measures GPU execution and presentation on macOS. The offscreen suite measures the cost of rendering into a CPU-readable buffer. The [native viewer](../src/workbench/main.cpp) uses Nuski for windows, file dialogs, controls, painting and charts. You can inspect any [published report](../benchmarks/results) without installing another toolkit.

## Prerequisites

Run from a source checkout that includes `benchmarks/` and `scripts/`. The workbench is a developer tool built with the tests. It uses the checkout, Python interpreter and build directory selected at configure time. A standalone SDK installation does not include the probes.

| Requested program | Required tools and runtime |
| --- | --- |
| Nuski and the workbench | [Normal build prerequisites](testing.md#one-time-setup) including a C++20 compiler, CMake 3.24 or newer, Ninja and Python 3.10 or newer. No Python packages are needed. The viewer needs a desktop or one of its headless flags. |
| Qt | Qt 6.2+ Core, Gui and Quick development files matching your compiler and architecture. The reference runs use 6.12.1. Point `CMAKE_PREFIX_PATH` at the kit containing `lib/cmake/Qt6`. Ensure the kit's runtime libraries are discoverable. |
| Dear ImGui | The [separate CMake project](../benchmarks/peers/CMakeLists.txt) fetches [v1.93.1](https://github.com/ocornut/imgui/releases/tag/v1.93.1) and checks the archive SHA-256. The five-way desktop suite uses OpenGL and GLFW 3.4. The dedicated macOS suite uses the official Metal renderer and GLFW. The build can fetch GLFW with a pinned checksum. Install the platform headers for OpenGL and the chosen window system first. |
| Slint | Rust and Cargo. The [manifest](../benchmarks/slint/Cargo.toml) pins 1.19.1 with Winit and FemtoVG for desktop and the software renderer for pixel tests. |
| Tauri | Rust, Cargo and [Tauri platform prerequisites](https://v2.tauri.app/start/prerequisites/). Use a graphical session. Linux needs WebKitGTK 4.1 development libraries, GTK and pkg-config. Windows needs WebView2 and MSVC. macOS uses WKWebView. The [2.13.1 probe](../benchmarks/tauri/Cargo.toml) embeds static HTML and JS and needs no Node build. |

The Rust reference toolchain is 1.99.1. Cargo uses the [committed lockfile](../benchmarks/Cargo.lock) with `--locked --release`. Qt comes from the selected kit. The first optional build needs network access for uncached sources. Qt, Slint, Dear ImGui, Tauri and their dependencies belong to separate executables and have their own licenses. The main Nuski CMake project never fetches these peers.

On macOS install the Xcode command-line tools. On Windows use an x64 Visual Studio developer terminal with the C++ toolset and Windows SDK including `fxc`. Pick the matching Qt MSVC kit. Build in a short path, especially on Windows with Cargo.

## Run a comparison

The default suite opens one visible window at a time. Use an ordinary signed-in desktop. Close unrelated apps, connect AC power, disable sleep for the run and let the computer cool down after building. Leave all windows unobstructed on one display. Record the power policy, display scale, refresh settings and graphics driver with your experiment. Avoid remote sessions and concurrent builds.

```sh
# Nuski and its viewer only
python3 scripts/benchmark.py --build-only

# Optionally select some peers
python3 scripts/benchmark.py --with qt imgui slint --build-only

# Stage both suites for all five toolkits, plus Nuski application tests
python3 scripts/benchmark.py --all --internal --build-only --jobs 6

# Use the actual fixed refresh rate or omit the flag for an unknown or variable rate
python3 scripts/benchmark.py --all --run-only --refresh-hz 60
python3 scripts/benchmark.py --suite offscreen --all --run-only --internal
./build/compare/nuski_bench
```

On Windows use a Visual Studio developer prompt with the matching Qt kit, for example in PowerShell.

```powershell
$env:CMAKE_PREFIX_PATH = "C:\Qt\6.12.1\msvc2022_64"
$env:Path = "$env:CMAKE_PREFIX_PATH\bin;$env:Path"
python scripts/benchmark.py --all --internal --build-only
python scripts/benchmark.py --all --run-only
python scripts/benchmark.py --suite offscreen --all --internal --run-only
.\build\compare\nuski_bench.exe
```

The Windows reference used [Qt's documented swap interval override](https://doc.qt.io/qt-6/qtquick-visualcanvas-scenegraph.html) after two default Qt Quick runs failed to finish 432 frames in 75 seconds. For that configuration, run the following commands in a fresh PowerShell session. Substitute your own monitor rate. The Mac used the Qt default. The JSON field `requestedPacing` identifies the request. Drivers and compositors can override it.

```powershell
$env:QSG_NO_VSYNC = "1"
python scripts/benchmark.py --all --run-only --refresh-hz 165
```

On Windows, even the hidden Tauri probe needs an interactive [WebView2 desktop](https://learn.microsoft.com/en-us/troubleshoot/microsoft-edge/development/webview2-fails-as-system-user). If Windows reports an invalid window handle after a background build, run the probes from the signed-in desktop.

- `--build-dir PATH` selects a Ninja Release directory, defaulting to `build/compare`. Use a clean directory when changing toolchains or Qt kits. A desktop build prepares both protocols. An offscreen-only build can replace shared Rust binaries, so rebuild the desktop suite before switching back.
- `--rounds N` accepts 1–20. The published protocol uses five. `--jobs` affects compilation only. Each process runs alone. Repeat complete runs with separate `--output PATH` files when comparing small changes.
- `--available` uses the last build manifest, or existing recognized probes in a manually configured build. `--run-only --with qt` requires Nuski and Qt. `--all` requires all five. A missing executable, changed fingerprint, timeout, unsupported backend, mismatched surface or invalid sample fails the requested run. The output is replaced only once the entire suite passes.
- `--internal` appends [bench_nuski](../tests/bench_nuski.cpp) measurements after the comparison. These cover editor reflow, shaping, virtualized models, charts, storage and software damage tracking. Run `./build/compare/bench_nuski` for the complete standalone report.

## Explore the charts

![Windows bar scene with five desktop traces and P95 callback intervals](assets/windows-bars.png)

The viewer checks the build directory for `desktop.json`, loads the published desktop reports, then adds local `comparison.json`, the published offscreen reports, `build/metal-compare/metal.json` and the published Metal report. Each `--report FILE` adds an explicit report in place of automatic discovery. The machine menu identifies the suite and date.

- **Cadence** displays milliseconds between callbacks. The rows keep a fixed order. Choose median, P95 or P99 to scale the bars, and switch scenes to see how the traces change.
- **Process** compares launch to first callback, active CPU and resident memory across the entire desktop run. Each bar shows the median across processes for the chosen metric. The history below continues to display the selected scene. Missing counters appear as `n/a`.
- **Metal** compares GPU duration, time on the host, drawable acquisition and frame age. All platforms can open these reports. On macOS **Run Metal** builds and runs both renderers and replaces the local Metal report.
- **Offscreen** sorts the bars from shortest to longest by the selected percentile of batch averages, in microseconds per frame.
- **Sample history** uses sample index as its horizontal axis. Programs run sequentially. Their samples with the same index were collected at different times. Hover for values, scroll to zoom, drag to pan or choose **Reset zoom**. Isolate one framework to see its timing point and a refresh-period reference when a rate was supplied.
- **Run desktop** and **Offscreen** start the corresponding suite with `--available` in the background. The viewer reloads the new file on success. These buttons replace the previous local result including any `internal` section. Save archival runs with `--output`. Viewing is available in all configurations. Running requires a Release build with installation enabled.
- **Open report** imports JSON. **Export CSV** includes all scenes, even when filtered. Desktop CSV repeats per-round process statistics alongside each raw interval. Use one copy per framework and round when aggregating them.

Headless export uses the first selected report.

```sh
./build/compare/nuski_bench --report benchmarks/results/desktop/macos-arm64.json \
    --headless-audit --screenshot build/workbench.png --csv build/intervals.csv
ctest --test-dir build/compare -R '^benchmark_' --output-on-failure
```

The viewer also implements `--agent-stdio` for [Nuski automation](agent-quickstart.md). The [regression tests](../tests/test_comparison.py) exercise chart controls and CSV, independently reconstruct reference images, check timing math and reject inconsistent data.

## Measurement protocol

In the five-way suites each round launches fresh processes in the order Nuski, Qt, Slint, Dear ImGui and Tauri, omitting unselected peers. The first entry moves to the end after each round. Every process runs tiles, bars and dense tiles in that order. A frame clears the background to `#0f1721` and alternates opaque rectangles between `#5f85ff` and `#40edba` by the parity of the zero-based rectangle index plus phase.

| Scene | Geometry in the 960 × 600 area |
| --- | --- |
| `tiles` | 10 × 6 cells of 96 × 100, inset two on all sides |
| `bars` | 320 bars two units wide at `x = 3 * i`, bottom aligned, height `40 + (37 * i + 73 * phase) % 540` |
| `dense` | 40 × 24 cells of 24 × 25, inset two on all sides. On desktop the top edge moves to `(y + 600 - 3 * phase) % 600`. The viewport clips the bottom. |

### Metal on macOS

![Nuski workbench comparing three Nuski paths with two Dear ImGui Metal configurations](assets/metal-benchmark.png)

Use an unlocked Mac and keep the windows visible on one display. Install the Nuski prerequisites, including the Metal compiler, and allow the [peer build](../benchmarks/peers/CMakeLists.txt) to download Dear ImGui 1.93.1 and GLFW 3.4 if needed. Qt, Cargo and a WebView build are unnecessary for this comparison. The script builds two Release binaries under `build/metal-compare`. To separate compilation from measurement, add `--build-only` first, let the machine cool, then run the ordinary command. The second build is incremental.

```sh
python3 scripts/benchmark_metal.py --jobs 8
# Optional viewer and raw sample export
python3 scripts/benchmark.py --build-only
./build/compare/nuski_bench --report build/metal-compare/metal.json --csv build/metal.csv
./build/compare/nuski_bench --report build/metal-compare/metal.json
```

The [runner](../scripts/benchmark_metal.py) rotates the first configuration after each round. Five rounds put each path in every launch position once. Each path uses display sync, the same [scene generator](../benchmarks/desktop/cadence.h) and a 960 × 600 logical viewport. The runner checks device name, physical size and drawable limit. Each application submits until Core Animation confirms a first presentation. This matters because early frames can be discarded while a window becomes visible. These submissions have separate `startup` counts. Then each scene gets 24 warmup frames and 120 measured frames. The default run takes roughly four minutes on the reference display.

| ID | Renderer | Drawable limit | Purpose |
| --- | --- | ---: | --- |
| `reference` | Nuski general signed distance field shader | 3 | Same executable and CPU recording path as the optimized cases, with solid batches disabled |
| `imgui` | Dear ImGui GLFW + Metal | 3 | Default queue depth for the comparison |
| `render` | Nuski optimized | 3 | Isolate rendering changes with adaptive pacing off |
| `two` | Dear ImGui GLFW + Metal | 2 | Match the shallower drawable queue |
| `combined` | Nuski optimized | 2 | Also pace continuous redraws requested from `onFrame` |

The [Nuski presenter](../src/gpu/metal_presenter.mm) borrows the draw list during encoding. The [batch planner](../src/gpu/metal_rects.h) only packs eligible opaque, pixel-aligned rectangles with simple clips. A 12-byte record and four strip vertices replace a 64-byte general primitive and six vertices. A fully opaque cover of the viewport becomes the clear color and supersedes earlier draws. Mixed content keeps painter order and bounds pipeline changes. [Parity checks](../tests/test_gpu_parity.cpp) and [path tests](../tests/test_render_paths.cpp) exercise clipping, overdraw and fallback separately. The [Dear ImGui probe](../benchmarks/metal/imgui.mm) uses `AddRectFilled` and the upstream Metal backend. Neither application reads pixels back in the timed loop.

The [receipt code](../benchmarks/metal/samples.h) attaches callbacks before commit. The probes allow 1.25 seconds for outstanding receipts at shutdown. Each frame in `nuski.metal.v1` stores five times in seconds followed by Nuski’s solid instance and batch counts. The latter two columns are zero placeholders for ImGui.

| Metric | Calculation | Interpretation |
| --- | --- | --- |
| GPU | `GPUEndTime − GPUStartTime` after completion | Duration of the command buffer, in µs in the viewer |
| Host | `beforeCommitS − startS − drawableWaitS` | Elapsed time in µs, including UI generation and encoding. Other stalls or scheduling can contribute. Process CPU usage has a separate metric. |
| Wait | Time inside `nextDrawable` | Time waiting for a reusable surface, in ms |
| Frame age | `presentedS − startS` | Time in ms from frame construction to confirmed presentation. Excludes scheduling before work begins. |
| Shown Hz | Reciprocal of the mean consecutive presentation interval | Uses the last warmup as the predecessor. Missing receipts suppress the rate. |

Nuski reconstructs the start from the time at entry to `onFrame` minus the reported render and presentation durations. ImGui samples the start before `ImGui_ImplGlfw_NewFrame` after event polling. Host timings are approximate. The two apps acquire their drawables at different points during frame construction. Earlier scheduling, input delivery and panel response fall outside the frame-age timer. Reducing the queue and moving waits before frame construction can make content fresher at unchanged display throughput. A difference between `render` and `combined` includes both policy changes.

The [published M4 data](../benchmarks/results/metal/macos-arm64.json) retains every launch and warmup. A presentation time of zero means discarded and −1 means unresolved. The JSON counts both and retains their valid GPU durations. Age only includes confirmed presentations. The workbench requires complete measured presentations to chart a run. CSV contains one row per measured frame, all four durations in µs, plus the case, scene, frame and round. Inspect the JSON for startup, warmup and individual timestamps. Use separate `--output PATH` files to retain reruns.

On this M4, the optimized three-drawable path used less median GPU time than three-drawable ImGui in all five rounds of each scene. Packing has a host cost. For scrolling its median was 162.46 µs versus 131.65 µs for the general shader and 185.58 µs for ImGui. Its P99 was 326.87 µs versus 217.79 µs and 254.17 µs respectively. Compare distributions across independent launches, since frames within a launch are correlated. The experiment covers solid graphics at this display rate. It cannot predict the cost of a text editor or end-to-end input latency.

### Desktop cadence

The published five-way desktop and pixel data come from an earlier checkout before the dedicated Metal changes. Their source hashes remain in the original reports.

The reference M4 used a 1920 × 1080 display at 60 Hz. The Windows laptop reported 1920 × 1080 at 165 Hz on Intel Iris Xe and also had a GeForce RTX 3060 Laptop GPU. The display connection alone cannot identify the adapter selected by each application.

The [desktop runner](../scripts/benchmark_desktop.py) records 24 warmup callbacks and 120 individual intervals per scene. Phase advances from 0 to 143 and resets between scenes. Timing starts from the last warmup callback. Five rounds yield **600 intervals per toolkit per scene**. No screenshot, hash, GPU readback or explicit GPU completion fence is added to the timed workload. Normal presenter synchronization stays enabled.

| Probe | Timing point and checks |
| --- | --- |
| [Nuski](../benchmarks/desktop/nuski.cpp) | `WindowSession::onFrame` after a successful, recorded GPU submission on an exposed window. Rejects software fallback, skipped submissions and backend changes. |
| [Qt Quick](../benchmarks/peers/desktop_qt.cpp) | Delivery of `frameSwapped` on the GUI thread after the rectangle nodes have updated. Requires an exposed window and a supported graphics API. |
| [Slint](../benchmarks/slint/src/desktop.rs) | `AfterRendering` for the requested scene and phase, using Winit and FemtoVG with native OpenGL. |
| [Dear ImGui](../benchmarks/peers/desktop_imgui.cpp) | Return from `glfwSwapBuffers` with requested interval one and the standard OpenGL 3 backend. Rejects iconification and known software GL renderer names. |
| [Tauri](../benchmarks/tauri/ui/probe.js) | `performance.now()` after Canvas 2D drawing inside `requestAnimationFrame`. A visible frameless WebView keeps the full content area. No per-frame readback or RPC. |

The runner requires stable, equal physical framebuffer sizes. The OS scale can make the physical surface larger than the logical area. A graphics API name alone cannot establish hardware acceleration in every driver or WebView. The desktop probes share geometry, with no pixel-equivalence guarantee across APIs. These scenes stress drawing and scheduling. They contain no text editing, input dispatch workload or application data model.

**Interpret the interval in the context of its callback.** A buffered submission can run ahead of scanout. Backpressure can block a later frame. Multiple callbacks can fall within one refresh. Windows Nuski uses a double-buffered flip chain with [DXGI interval zero](https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgiswapchain-present), a bounded frame ring and no tearing flag. Newer work can supersede a queued frame. This avoids an observed quarter-second queue stall on the test laptop. Keep the desktop compositor and driver configuration in mind when comparing with GLFW or Qt. Use a system presentation trace or external capture to study actual display latency.

The median averages the middle pair. P95 and P99 use 1-based nearest ranks rounded up. `maxUs` keeps the largest interval. `callbacksPerSecond` is the reciprocal of the mean interval in seconds. When `--refresh-hz` is supplied, `longIntervals` counts samples strictly above 1.5 nominal periods. An evenly paced 60 Hz callback stream will exceed this threshold on a 165 Hz panel. A burst of callbacks can also hide a presentation stall. Read this count alongside the trace. It cannot count dropped display frames. Every sample, including outliers, stays in the JSON.

### Launch, CPU and memory

![Main-process CPU usage, startup, and resident memory on Apple M4](assets/benchmark-process.png)

A parent timer starts before process creation and ends when it reads the first callback marker. This includes scheduling, setup, pipe delivery and, for Tauri, IPC. File and shader caches can persist between launches. The parent samples the main PID at the first callback, after all scenes and roughly one second later while the window remains open and animation has stopped.

Active CPU is `100 × activeCpuMs / activeWallMs`, where 100% represents one busy logical core. The interval includes scene transitions and remaining warmup frames. RSS is the end-of-animation resident set or Windows working set. `idleCpuMs` and `idleWallMs` describe the short idle sample. CPU clocks use Linux process ticks, Windows process times or [Darwin task counters](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/kern/bsd_kern.c) converted with the hardware timebase. Sparse sampling and OS timer granularity limit accuracy.

**Main PID only.** The Windows Tauri host accumulated zero additional CPU ticks between markers in all five runs. The WebView still did work in other processes. Treat a reported zero as below the counter’s resolution for that PID. Helper processes, including WebView renderers and GPU services, are excluded. Treat these as diagnostics of the host process. Comparing total application CPU or memory would require counting the whole process tree and accounting for shared pages.

### Offscreen pixel diagnostics

The separate `--suite offscreen` protocol uses a 960 × 600 CPU-readable RGBA8 buffer. It alternates phases 0 and 1 with a stationary dense grid.

1. Draw both phases and compute FNV-1a 32 over the complete row-major RGBA bytes outside timing. Require the [independently calculated checksums](../tests/test_comparison.py).
2. Warm up with five batches per scene, then time 25 batches of 16 frames each. Divide elapsed microseconds by 16. Five rounds give 2,000 timed frames and **125 batch means** per framework per scene.
3. Keep every batch. Median and P95 describe the means. The viewer can also derive P99 from them. Batching smooths individual stalls and helps with timer quantization. A 1 ms WebView timer creates 62.5 µs steps per frame.

C++ uses [steady_clock](../benchmarks/probe.h), Rust uses `Instant` and JavaScript uses `performance.now()`.

#### Offscreen implementations

- **Nuski** records painter commands, clears the surface and invokes its normal single-threaded software rasterizer. The source includes the [pixel-aligned opaque rectangle path](../src/gfx/software_backend.cpp) covered by [clipping and damage tests](../tests/test_gfx_simd_damage.cpp).
- **Qt** opens a painter, clears and draws onto a reused premultiplied RGBA8888 image and ends the painter. For opaque output, premultiplied and straight color bytes agree.
- **Slint** updates the phase of an existing declarative scene, requests a redraw and renders to a software buffer in `NewBuffer` mode. Component setup and initial repeater creation happen before timing.
- **Dear ImGui** builds each frame and consumes indexed `ImDrawData`. The included CPU backend handles just these opaque axis-aligned quads using row fills. It omits general triangle rasterization, textures, blending and hardware submission. This favors this workload.
- **Tauri** executes JavaScript in a real hidden system WebView. Canvas 2D requests `willReadFrequently` and calls `getImageData` per frame, forcing a readable copy. The WebView controls acceleration and allocation. Tauri sends one completion message after timing. Readback can be expensive compared with showing the same canvas directly.

The drawing APIs, amount of framework bookkeeping and buffer ownership differ. Treat this as the cost of these specific implementations for a common output. Display presentation, GPU throughput, startup, memory, input latency and installed size require separate experiments. The [Nuski-only tests](../README.md#nuski-application-workloads) use separate scenes and timers.

## Comparing desktop applications

To choose a framework for a product, try the same interaction in each candidate. For example, open a 100,000-row table, filter it, scroll it and restore the selection by keyboard. Record the visible row count, fonts, display scale, refresh rate and backend. Include the time from input to a presented frame. The rectangle probes above deliberately isolate a different operation.

| Toolkit | Integration decisions for that experiment | How to automate it |
| --- | --- | --- |
| Nuski | Use a managed window, `TableView` and a model. Keep the same IDs in headless and native runs. Check the platform accessibility bridge in the native run. | [AgentBridge and the test harness](agent-quickstart.md) can drive actions, query the semantic tree and compare rendered frames. |
| Qt | Specify Widgets or Qt Quick, the item model and view, and any delegate code. Identify static or shared [deployment and plugins](https://doc.qt.io/qt-6/deployment.html). | [Qt Test](https://doc.qt.io/qt-6/qtest-overview.html) covers C++ tests. [Qt Quick Test](https://doc.qt.io/qt-6/qtquicktest-index.html) runs QML test cases. |
| Slint | Choose a list model and explicitly record the backend and renderer. Measure on the intended window system or framebuffer. | The [Slint testing backend](https://docs.rs/i-slint-backend-testing/latest/i_slint_backend_testing/) simulates a display. Use a rendering backend for actual pixel measurements. |
| Dear ImGui | Specify the host loop, input integration, clipping of unseen rows, graphics backend and frame synchronization. These affect the cost of a frame. | The separate [Dear ImGui Test Engine](https://github.com/ocornut/imgui_test_engine) supports widget automation and regression tests. |
| Tauri | Specify the frontend framework, virtualized table implementation, WebView version and which operations cross the Rust boundary. | The [mock runtime](https://v2.tauri.app/develop/tests/) exercises application logic. For a running WebView use the documented [WebDriver options](https://v2.tauri.app/develop/tests/webdriver/). |

For a footprint comparison, package the same application functionality in each system and disclose prerequisites already supplied by the OS. Count application files, shared libraries, plugins, web assets, runtime installers and the resident memory of helper processes separately. Comparing executable bytes alone favors programs that delegate work to external runtimes.

## Reports and maintenance

The desktop and offscreen JSON schemas store UTC time, OS, CPU, architecture, compiler, Nuski LTO setting, applicable Rust and WebView versions, initial order and probe versions. Preserve the full JSON. CSV summarizes the active comparison and omits the optional Nuski-only `internal` section.

- [`nuski.metal.v1`](#metal-on-macos) records the source and executable fingerprints, host, five configurations, launch order, per-frame timing receipts and recomputed summary. The runner rebuilds both executables and checks that the source fingerprint stayed stable.
- `nuski.desktop.v1` keeps the API, timing point, requested pacing, executable fingerprint, logical and physical size, refresh rate and per-process samples. `rows.<framework>.samples.<scene>.us` holds individual intervals in microseconds, concatenated in round order. The workbench converts to milliseconds for display.
- `nuski.offscreen.v1` keeps the phase checksums and batch parameters. The same `us` field holds means of 16 frames, in microseconds. The workbench checks the protocol and recomputes percentiles before drawing either kind of report.

`sourceSha256` covers selected source files, headers, shaders, build definitions, comparison runner, Rust lockfile and primary internal benchmark sources with normalized line endings. The desktop and offscreen builds create a manifest of measured program hashes per suite. A subsequent run checks the selected executables and source fingerprint against that manifest. Manually configured builds without manifests are marked `verifiedBuild: false`. The hashes do not identify every installed library, compiler flag or OS setting. Use a fresh directory before publishing.

For a new Metal reference, save a complete five-round run as `benchmarks/results/metal/macos-arm64.json`. Check per-launch medians, startup counters, device and surface consistency, frame receipts and the prose alongside the generated tables.

To refresh the five-way [reference set](../README.md#measured-results), use one source revision on each physical host and run both five-round commands above with the display rate supplied for desktop and `--internal` on the offscreen run. Review logs and metadata. Use the filenames `macos-arm64.json`, `windows-x64.json` and `linux-x64.json` under `benchmarks/results/desktop/` for visible runs and `benchmarks/results/` for pixel runs. Keep busy-host data under `provisional/`. The `baseline/` reports predate the narrow-span and tile-binning fixes. They used the same offscreen protocol in this development checkout. They are historical observations and carry a different source fingerprint. Refresh `docs/assets/linux-binary-sizes.json` from `build/quality/release/binary-sizes.json` after the Linux runtime contract passes.

```sh
python3 scripts/benchmark_tables.py
python3 scripts/benchmark_tables.py --check
./build/compare/nuski_bench --report benchmarks/results/desktop/macos-arm64.json \
    --screenshot docs/assets/benchmark-workbench.png --headless-audit
```
