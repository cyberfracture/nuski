# Nuski

**Build native desktop applications in C++20 for Linux, macOS and Windows.** Nuski combines a retained widget tree, GPU rendering, an in-tree software renderer and headless UI automation. Its 22 static CMake modules use the standard library and platform APIs. Applications need no bundled third-party C/C++ framework libraries, meta-object compiler, QML engine or JavaScript runtime.

[Release 1.4.1](CHANGELOG.md) · [Build an app](#build-an-application) · [Compare frameworks](#nuski-vs-qt-slint-dear-imgui-and-tauri) · [Benchmark results](#measured-results) · [API guide](docs/agent-quickstart.md) · [License](#licensing-and-support)

![Nuski Benchmark Workbench displaying a five-framework comparison with desktop intervals and interactive sample history](docs/assets/benchmark-workbench.png)

The [Benchmark Workbench](src/workbench/main.cpp) is a Nuski application. Its bars use Nuski's painter and its sample traces use `Nuski::canvas`. [Build the workbench from source](docs/benchmarks.md) to run comparisons on your own hardware. The reference reports retain the 1.3.0 version string from the [development build measured before the 1.4.0 version bump](https://github.com/kuzkicom/nuski/tree/8cbe23a9ecf46d2c2f80590bd0ac1e0efadeed63).

For native preferences, themes, file selection, toolbars and second-launch handling, see [shared desktop controls](docs/shared-desktop.md). The [Qt Widgets migration guide](docs/qt-migration.md) covers Designer inventory, release comparisons and runtime verification.

## What you can build

- **Editors and desktop utilities.** The [settings example](examples/settings/main.cpp) manages a document, an independent preview window, commands, undo, persistent state and close confirmation. See [desktop controls](docs/buttons.md), [text input](docs/text-input.md) and [background tasks](docs/desktop-foundations.md).
- **Engineering tools and dashboards.** Combine docking, virtual lists and tables, real-time charts and PDF export. The [workbench](src/workbench/plots.h) demonstrates interactive charting. The [holo module](include/nuski/holo) adds meshes, heightfields, cartography and technical drafting.
- **Testable interfaces.** Run the same widget tree in a native window or headlessly. Stable semantic IDs let tests drive controls, compare snapshots and capture frames. The Gallery and Apex suites each exercise 432 layout configurations. See [testing](docs/testing.md).

| Platform | Native window | GPU path | Accessibility |
| --- | --- | --- | --- |
| Linux | Wayland or X11 via XCB | Vulkan | AT-SPI2 |
| macOS | Cocoa | Metal | NSAccessibility |
| Windows | Win32 | Direct3D 12 | UI Automation |

Both raw and managed windows default to GPU-first rendering with software fallback. [Choose software explicitly](docs/application.md) for deterministic headless testing or CPU-readable images. System integration uses native APIs, including Objective-C++ glue on macOS. The [Linux runtime checks](scripts/check_contracts.py) restrict linked libraries to libstdc++, libm, libgcc_s and libc. Optional runtime loads cover Wayland, XCB, xkbcommon, Vulkan, PulseAudio and ALSA. See [data and platform notices](THIRD_PARTY_NOTICES.md).

## Try the workbench

From the repository root, use CMake 3.24+, Ninja, Python 3.10+ and a C++20 toolchain. On Windows use an x64 Visual Studio developer prompt, `python` and `build\compare\nuski_bench.exe`. On macOS install the Xcode command-line tools.

```sh
# Build the native viewer and Nuski probe. No peer frameworks required.
python3 scripts/benchmark.py --build-only
./build/compare/nuski_bench
```

Choose **Iris Xe** or **RTX 3060** to switch between the Windows recordings. The shortcuts open **Qt D3D12**, **Qt D3D11**, **GPU trace** and **20-run check** on any OS. Choose **M4 Metal** for the Mac GPU comparison. **All reports** also lists [**Sustained**](docs/benchmarks.md#sustained-windows-runs), local runs and the five-framework references. If you launch with `--report`, the viewer shows only the files you supplied.

Choose a scene. **Cadence** shows the median, P95 and P99 with a trace of every measured interval. Choose **By run** to [see each launch’s percentile](docs/assets/windows-p99.png). **Samples** restores the raw trace. Select a framework in the trace menu to see where it was timed. Scroll to zoom, drag to pan and reset to fit. **Process** compares startup, active CPU and resident memory for the main process. It excludes helpers such as WebView renderers. **Open report** adds a run and **Export CSV** saves all its samples.

Install the [optional prerequisites](docs/benchmarks.md#prerequisites) to compare other toolkits. Each runs as a separate program. Keep the windows visible on the same display throughout the run.

```sh
# Build once. Leave out --all for Nuski alone, or use --with qt imgui for a subset.
python3 scripts/benchmark.py --all --internal --build-only

# Run when the machine is idle. Supply the actual refresh rate or omit --refresh-hz.
python3 scripts/benchmark.py --all --run-only --refresh-hz 60
python3 scripts/benchmark.py --suite offscreen --all --internal --run-only
./build/compare/nuski_bench
```

**Run desktop** and **Offscreen** launch the available probes from the workbench. The default output is `build/compare/desktop.json`. The pixel diagnostic writes `build/compare/comparison.json`. An explicit `--all` requires all five programs to complete the chosen protocol. [Reproduction guide and raw data](docs/benchmarks.md).

To compare the two Metal renderers, select **M4 Metal** in the toolbar. On a Mac, choose **Run Metal** or run `python3 scripts/benchmark_metal.py --jobs 8`. The first build fetches the optional peer sources. [Metal protocol and charts](docs/benchmarks.md#metal-on-macos).

## Nuski vs Qt, Slint, Dear ImGui and Tauri

| Toolkit | How you build the UI | Where it fits | Visible benchmark |
| --- | --- | --- | --- |
| **Nuski** | Link C++20 modules and use retained widgets, reactive values and an optional C++ builder API. | Native editors and engineering tools that need custom rendering, accessibility and programmatic inspection of the same tree. | [A managed window and custom widget](benchmarks/desktop/nuski.cpp) submit through the platform GPU presenter. |
| **Qt** | Use [C++ Widgets](https://doc.qt.io/qt-6/qtwidgets-index.html) or [Qt Quick](https://doc.qt.io/qt-6/qtquick-index.html). Package the modules and plugins the app uses. | Conventional desktop controls, existing Qt code or a QML application. | [Qt Quick](benchmarks/peers/desktop_qt.cpp) updates reusable scene graph rectangles in C++. |
| **Slint** | Compile declarative [components](https://docs.rs/slint/latest/slint/) and connect them to application code. | Desktop and embedded interfaces that share a declarative design. | [Rust and Slint](benchmarks/slint/src/desktop.rs) update a rectangle repeater with Winit and FemtoVG. |
| **Dear ImGui** | Issue immediate-mode C++ calls every frame and integrate [platform and renderer backends](https://github.com/ocornut/imgui/blob/master/docs/BACKENDS.md). | [Tools and debug panels](https://github.com/ocornut/imgui) inside an existing rendering loop. | [ImGui draw lists](benchmarks/peers/desktop_imgui.cpp) use the official GLFW and OpenGL 3 backends. The [macOS probe](benchmarks/metal/imgui.mm) uses GLFW and Metal. |
| **Tauri** | Connect a web frontend to a [Rust host](https://v2.tauri.app/concept/architecture/) through commands and events. | Reuse HTML, CSS and JavaScript with the [platform WebView](https://v2.tauri.app/reference/webview-versions/). | [Canvas 2D](benchmarks/tauri/ui/probe.js) animates on `requestAnimationFrame` without pixel readback. |

See the [application comparison guide](docs/benchmarks.md#comparing-desktop-applications) for a shared table-view scenario, automation options and deployment considerations.

## Measured results

### Metal on Apple M4

The optimized path packs opaque, pixel-aligned fills into 12-byte instances. The general shader row uses the same Nuski build with that path disabled. These scenes isolate rectangle rendering. Text, rounded corners, shadows and complex clips can take other paths.

The first three numeric columns give **median / P99 GPU time in µs**. The remaining columns cover scrolling only and show median / P99 host time, median drawable wait, median / P99 frame age and display rate. The number after each configuration gives the drawable limit. Each cell summarizes 600 frames across five launches. All 9,000 measured frames had presentation timestamps.

<!-- metal-results:start -->

With **three drawables and no adaptive pacing**, Nuski used **11.8%, 23.5% and 36.4% less median GPU time** relative to Dear ImGui 1.93.1 for tiles, bars and scrolling. With **two drawables** and Nuski pacing enabled, Nuski used **15.6%, 10.9% and 19.7% less median GPU time** relative to two-drawable ImGui.

**[Raw frames](benchmarks/results/metal/macos-arm64.json)** macOS 27.3.1 · Apple M4 · 960 × 600 physical px · 2026-12-31 UTC

| Metal configuration | 60 tiles | 320 bars | 960 scrolling tiles | Host (µs) | Drawable wait (ms) | Age P50 / P99 (ms) | Shown (Hz) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Nuski general · 3 | 281.33 / 367.75 | 297.98 / 416.83 | 304.25 / 426.75 | 136.31 / 238.71 | 16.36 | 65.36 / 65.43 | 60.00 |
| Nuski optimized · 3 | 35.85 / 55.42 | 53.56 / 84.46 | 43.35 / 76.50 | 160.02 / 276.96 | 16.34 | 65.39 / 65.45 | 60.00 |
| Dear ImGui · 3 | 40.67 / 78.46 | 70.02 / 104.75 | 68.12 / 96.33 | 184.81 / 259.67 | 16.39 | 65.38 / 65.42 | 60.00 |
| Nuski optimized + pacing · 2 | 35.15 / 43.75 | 37.75 / 77.17 | 38.25 / 73.96 | 161.08 / 276.08 | 2.71 | 35.17 / 56.05 | 60.00 |
| Dear ImGui · 2 | 41.62 / 79.67 | 42.38 / 74.83 | 47.62 / 66.38 | 184.35 / 320.92 | 16.40 | 48.71 / 48.76 | 60.00 |

<!-- metal-results:end -->

With two drawables and adaptive pacing, Nuski started work closer to presentation. It moved most of the wait ahead of frame construction, leaving the event loop free. **Age** runs from frame construction through presentation and excludes that earlier delay. Measuring input latency would require an input event and a display endpoint. All configurations sustained 60 Hz. Nuski’s optimized three-drawable path had a lower GPU P99 than ImGui across all scenes. With two drawables, ImGui had the lower GPU P99 for bars and scrolling. Nuski’s median scrolling frame age was lower with adaptive pacing, while its P99 frame age was higher. [Explore the workbench](docs/assets/metal-benchmark.png) or [reproduce the comparison](docs/benchmarks.md#metal-on-macos).

### Windows D3D12 vs Qt Quick

The same laptop ran each comparison on two GPUs at 125% scaling. The probes checked the actual Direct3D adapter on every launch. Nuski folds opaque backgrounds into the clear color and can draw dense, disjoint tiles or narrow bars with their background in one pass. Overlapping fills retain painter order. Text, images and rounded clips use the general shader, so results for these rectangle scenes may differ from a full application.

Each row shows **median / P95 / P99 callback intervals in milliseconds**. Each pair used the same executables for six alternating launches per framework, yielding 720 samples per scene. Nuski reports a GPU submission and Qt delivers `frameSwapped` to the GUI thread. Both requested interval zero. These callbacks can run ahead of display refresh. **Max** is the longest interval across all three scenes. **Long gaps** counts intervals over 1.5 refresh periods. **First** is the median time from launch to first callback. [Reproduce the comparisons](docs/benchmarks.md#windows-d3d12-vs-qt-quick) or choose **Qt D3D12** and **Qt D3D11** in the workbench toolbar.

**The longer test caught stalls that the short comparisons missed.** On this laptop the RTX 3060 had a lower Nuski P99 in the [sustained run](#sustained-rendering), yet 12 of 18 windows recorded a pause over 400 ms. The longest Iris Xe interval was 17.592 ms. For this workload on this display, keep the default minimum-power preference. [Inspect the longest RTX interval](docs/assets/windows-sustained.png).

<!-- windows-results:start -->

#### Intel(R) Iris(R) Xe Graphics

Windows 10.0.26300 · 12th Gen Intel(R) Core(TM) i5-12500H · 1200 × 750 physical px · 165 Hz · 2026-12-31 UTC

| Qt backend | Framework | API | 60 tiles | 320 bars | 960 scrolling tiles | Max (ms) | Long gaps | First (ms) |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [D3D12](benchmarks/results/desktop/windows-qt-d3d12.json) | Nuski 1.3.0 | D3D12 | 0.50 / 0.55 / 0.61 | 0.46 / 0.51 / 0.58 | 0.61 / 0.72 / 1.41 | 3.22 | 0 | 76.8 |
| [D3D12](benchmarks/results/desktop/windows-qt-d3d12.json) | Qt 6.12.1 | D3D12 | 1.53 / 2.08 / 2.71 | 1.50 / 1.84 / 2.16 | 1.54 / 1.98 / 2.14 | 7.37 | 0 | 108.5 |
| [D3D11](benchmarks/results/desktop/windows-qt-d3d11.json) | Nuski 1.3.0 | D3D12 | 0.50 / 0.57 / 0.82 | 0.45 / 0.51 / 0.57 | 0.61 / 0.69 / 1.48 | 3.40 | 0 | 72.4 |
| [D3D11](benchmarks/results/desktop/windows-qt-d3d11.json) | Qt 6.12.1 | D3D11 | 1.41 / 1.86 / 2.35 | 1.74 / 2.08 / 2.62 | 1.69 / 2.26 / 2.48 | 6.20 | 0 | 101.8 |

- Against **Qt D3D12**, Nuski’s median callback intervals were **60.3–69.6% shorter** across the three scenes. Nuski had the lower median in 18 of 18 paired scene runs, the lower P99 in 18 of 18 and the lower maximum in 13 of 18.
- Against **Qt D3D11**, Nuski’s median callback intervals were **63.7–74.0% shorter** across the three scenes. Nuski had the lower median in 18 of 18 paired scene runs, the lower P99 in 18 of 18 and the lower maximum in 14 of 18.

Nuski recorded the shorter P95 interval in 6 of 6 comparisons and the shorter P99 in 6 of 6.

In the [20-launch stability run](benchmarks/results/d3d12/windows-stability.json), 0 of 7,200 measured callback intervals exceeded one refresh period (6.06 ms). The longest interval was 3.95 ms.

#### NVIDIA GeForce RTX 3060 Laptop GPU

Windows 10.0.26300 · 12th Gen Intel(R) Core(TM) i5-12500H · 1200 × 750 physical px · 165 Hz · 2026-12-31 UTC

| Qt backend | Framework | API | 60 tiles | 320 bars | 960 scrolling tiles | Max (ms) | Long gaps | First (ms) |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [D3D12](benchmarks/results/desktop/windows-rtx-qt-d3d12.json) | Nuski 1.3.0 | D3D12 | 0.46 / 0.53 / 0.64 | 0.45 / 0.53 / 0.57 | 0.44 / 0.53 / 0.57 | 2.37 | 0 | 222.1 |
| [D3D12](benchmarks/results/desktop/windows-rtx-qt-d3d12.json) | Qt 6.12.1 | D3D12 | 1.61 / 2.26 / 496.21 | 1.69 / 1.96 / 2.10 | 1.83 / 2.23 / 2.47 | 513.13 | 10 | 323.4 |
| [D3D11](benchmarks/results/desktop/windows-rtx-qt-d3d11.json) | Nuski 1.3.0 | D3D12 | 0.46 / 0.53 / 0.62 | 0.46 / 0.54 / 0.56 | 0.45 / 0.53 / 0.68 | 2.26 | 0 | 225.5 |
| [D3D11](benchmarks/results/desktop/windows-rtx-qt-d3d11.json) | Qt 6.12.1 | D3D11 | 1.37 / 1.62 / 2.22 | 1.44 / 1.95 / 4.62 | 1.58 / 1.76 / 1.98 | 518.32 | 11 | 279.6 |

- Against **Qt D3D12**, Nuski’s median callback intervals were **71.7–75.9% shorter** across the three scenes. Nuski had the lower median in 18 of 18 paired scene runs, the lower P99 in 18 of 18 and the lower maximum in 18 of 18.
- Against **Qt D3D11**, Nuski’s median callback intervals were **66.4–71.4% shorter** across the three scenes. Nuski had the lower median in 18 of 18 paired scene runs, the lower P99 in 18 of 18 and the lower maximum in 17 of 18.

Nuski recorded the shorter P95 interval in 6 of 6 comparisons and the shorter P99 in 6 of 6.

In the [20-launch stability run](benchmarks/results/d3d12/windows-rtx-stability.json), 0 of 7,200 measured callback intervals exceeded one refresh period (6.06 ms). The longest interval was 2.35 ms.

#### Process costs in the primary D3D12 pairs

Both programs performed the same number of callbacks. Each column shows the median across six launches. CPU % measures the share of one logical core during each active interval. A long wait lowers this percentage. CPU time shows how much processor time the main process used. The working set is sampled at the end of animation.

| GPU | Framework | CPU time (ms) | Elapsed (ms) | CPU % | Working set (MiB) |
| --- | --- | ---: | ---: | ---: | ---: |
| Intel(R) Iris(R) Xe Graphics | Nuski | 54.7 | 228.3 | 23.9 | 39.7 |
| Intel(R) Iris(R) Xe Graphics | Qt | 296.9 | 676.9 | 42.1 | 79.3 |
| NVIDIA GeForce RTX 3060 Laptop GPU | Nuski | 132.8 | 200.7 | 68.1 | 114.4 |
| NVIDIA GeForce RTX 3060 Laptop GPU | Qt | 359.4 | 1716.8 | 23.3 | 135.2 |

#### RTX 3060 with the Qt basic render loop

The default Qt loop produced several gaps near half a second on this laptop. These separate pairs requested `QSG_RENDER_LOOP=basic` with the same adapter, binaries and interval settings. All gaps remain in the samples. [Reproduce the control runs](docs/benchmarks.md#qt-render-loop-check).

| Qt backend | Framework | API | 60 tiles | 320 bars | 960 scrolling tiles | Max (ms) | Long gaps | First (ms) |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [D3D12](benchmarks/results/desktop/basic-windows-rtx-qt-d3d12.json) | Nuski 1.3.0 | D3D12 | 0.46 / 0.52 / 0.75 | 0.45 / 0.55 / 0.58 | 0.46 / 0.54 / 0.64 | 2.41 | 0 | 217.5 |
| [D3D12](benchmarks/results/desktop/basic-windows-rtx-qt-d3d12.json) | Qt 6.12.1 | D3D12 | 1.67 / 2.38 / 4.20 | 1.73 / 2.30 / 2.58 | 1.81 / 2.21 / 2.42 | 512.32 | 6 | 332.7 |
| [D3D11](benchmarks/results/desktop/basic-windows-rtx-qt-d3d11.json) | Nuski 1.3.0 | D3D12 | 0.46 / 0.53 / 0.57 | 0.46 / 0.55 / 0.64 | 0.45 / 0.53 / 0.57 | 1.08 | 0 | 250.0 |
| [D3D11](benchmarks/results/desktop/basic-windows-rtx-qt-d3d11.json) | Qt 6.12.1 | D3D11 | 1.32 / 1.53 / 1.79 | 1.39 / 2.00 / 498.69 | 1.50 / 1.64 / 1.99 | 520.86 | 10 | 215.0 |

Nuski recorded the shorter P95 interval in 6 of 6 comparisons and the shorter P99 in 6 of 6.

#### Sustained rendering

Each Nuski window ran eight cycles of all three scenes. These intervals include the initial frames and scene changes. **Total** sums the time between the first and last callback of each launch. The last column counts launches with at least one interval over 400 ms. Choose **All reports → Sustained** in NuskiBench to [inspect and reproduce the spikes](docs/benchmarks.md#sustained-windows-runs).

| GPU | Intervals | Total (s) | Median (ms) | P99 (ms) | Max (ms) | Over one period | Over 400 ms | Launches affected |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Intel(R) Iris(R) Xe Graphics](benchmarks/results/d3d12/windows-continuous.json) | 62,190 | 32.68 | 0.505 | 0.694 | 17.592 | 1 | 0 | 0 of 18 |
| [NVIDIA GeForce RTX 3060 Laptop GPU](benchmarks/results/d3d12/windows-rtx-continuous.json) | 62,190 | 39.40 | 0.425 | 0.636 | 597.398 | 32 | 24 | 12 of 18 |

<!-- windows-results:end -->

The RTX runs include Qt gaps near 500 ms with both render loop settings. The [control results](docs/benchmarks.md#qt-render-loop-check) show how a few such gaps can change P99. They do not establish the cause. In the primary D3D12 comparison, Nuski’s uncapped active CPU use rose from 24% of one logical core on Iris Xe to 68% on RTX, and its median working set rose from 40 to 114 MiB. Use **Process** to see the tradeoff.

The Win32 event loop stays available for input and timers while waiting for the next frame slot. The callback intervals above include that wait. View the [Iris Xe scrolling traces](docs/assets/windows-d3d12.png) and [RTX 3060 bar P99 by launch](docs/assets/windows-rtx.png) in NuskiBench. Windows applications can [request the high-performance GPU](docs/application.md#choosing-a-windows-gpu) when the extra power use is worthwhile.

**GPU trace** opens a [separate Nuski-only experiment](docs/benchmarks.md#windows-gpu-trace). It compares the general shader, plain fills and automatic path selection. On Windows, choose **Run trace** there to measure your machine. [**Find peak**](docs/assets/windows-peak.png) zooms to the slowest sample and shows its launch and position. In a GPU trace, the status line shows all four timings for that frame. **20-run check** shows a separate uninstrumented stability run. The Qt comparison uses only paired launches.

<a id="visible-desktop-windows"></a>

### Five-framework desktop reference

The five-framework desktop and offscreen runs use the same measured sources as the D3D12 and Metal comparisons. The [Windows desktop run](benchmarks/results/desktop/windows-x64.json) matched Nuski and Qt on Iris Xe. The other three frameworks choose their own devices. The desktop ImGui row uses OpenGL. Use the dedicated experiment above for Metal GPU times.

**Each scene shows median / P95 / P99 callback intervals in milliseconds.** Five rotated rounds give 600 individual intervals per framework per scene after warmup. Each scene occupies 960 × 600 logical pixels. The machine names link to raw data, including startup times, CPU and memory samples. **First** is median elapsed time from process launch to the first reported callback. **Max** is the longest of the 1,800 intervals. **Long gaps** counts those above 1.5 refresh periods.

The clock stops at different points, from a WebView drawing callback to return from a buffer swap. Display pacing, buffering and scheduling affect the result. A callback can arrive before a frame reaches the screen. Use the [timing points](docs/benchmarks.md#measurement-protocol) to interpret each row. These intervals cannot establish GPU execution time, input latency or displayed FPS.

<!-- desktop-results:start -->

**[macOS](benchmarks/results/desktop/macos-arm64.json)** 27.3.1 · Apple M4 · 960 × 600 physical px · 60 Hz · 2026-12-31 UTC

| Framework | API | 60 tiles | 320 bars | 960 scrolling tiles | Max (ms) | Long gaps | First (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Nuski 1.3.0 | Metal | 16.66 / 16.78 / 16.90 | 16.66 / 16.75 / 16.83 | 16.66 / 16.76 / 16.88 | 17.15 | 0 | 173.7 |
| Qt 6.12.1 | Metal | 16.66 / 17.09 / 18.61 | 16.66 / 16.81 / 18.58 | 16.66 / 16.99 / 17.99 | 18.73 | 0 | 165.9 |
| Slint 1.19.1 | OpenGL | 16.66 / 16.76 / 16.89 | 16.66 / 16.75 / 16.81 | 16.66 / 16.96 / 18.04 | 18.54 | 0 | 220.3 |
| Dear ImGui 1.93.1 | OpenGL | 3.46 / 16.76 / 16.91 | 13.36 / 16.64 / 16.79 | 8.23 / 13.83 / 13.86 | 18.18 | 0 | 182.0 |
| Tauri 2.13.1 | Canvas2D | 17.00 / 19.00 / 19.00 | 17.00 / 18.00 / 19.00 | 17.00 / 18.00 / 19.00 | 19.00 | 0 | 274.0 |

**[Windows](benchmarks/results/desktop/windows-x64.json)** 10.0.26300 · 12th Gen Intel(R) Core(TM) i5-12500H · 1200 × 750 physical px · 165 Hz · 2026-12-31 UTC

| Framework | API | 60 tiles | 320 bars | 960 scrolling tiles | Max (ms) | Long gaps | First (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Nuski 1.3.0 | D3D12 | 0.50 / 0.56 / 0.74 | 0.45 / 0.51 / 0.56 | 0.61 / 0.70 / 1.32 | 3.24 | 0 | 83.8 |
| Qt 6.12.1 | D3D11 | 1.43 / 1.95 / 2.40 | 1.51 / 2.04 / 2.53 | 1.68 / 1.93 / 2.17 | 4.76 | 0 | 101.6 |
| Slint 1.19.1 | OpenGL | 15.99 / 16.28 / 16.36 | 16.01 / 16.23 / 16.31 | 16.00 / 16.23 / 16.32 | 32.33 | 1786 | 733.2 |
| Dear ImGui 1.93.1 | OpenGL | 15.98 / 16.25 / 16.32 | 15.89 / 16.28 / 16.34 | 15.89 / 16.29 / 16.36 | 16.53 | 1759 | 282.7 |
| Tauri 2.13.1 | Canvas2D | 7.60 / 8.40 / 8.70 | 7.60 / 8.30 / 8.50 | 7.50 / 8.20 / 8.50 | 14.30 | 4 | 247.5 |

Qt Quick used `QSG_NO_VSYNC=1` after its default configuration timed out twice. Nuski used DXGI interval zero. See [Windows reproduction](docs/benchmarks.md#run-a-comparison).


<!-- desktop-results:end -->

**Reading these runs.** On the 60 Hz M4, Nuski, Qt Quick and Slint all had median scrolling intervals near 16.66 ms. Their P99 values were 16.88, 17.99 and 18.04 ms respectively. ImGui’s OpenGL swap callback returned sooner. All five Metal configurations above displayed 60 Hz.

On Windows, Nuski reported 0.61 ms median and 1.32 ms P99 for scrolling. Qt Quick D3D11 reported 1.68 ms and 2.17 ms. The display period was about 6.06 ms. Slint and ImGui’s callback intervals often exceeded the 9.09 ms threshold. Those counts cannot tell us how many frames reached the display.

**Linux timing awaits an idle run.** The [provisional Linux samples](benchmarks/results/provisional/linux-x64.json) came from a busy workstation and stay out of the comparison tables and default charts.

### Offscreen pixel diagnostics

**Median / P95 in µs per frame, lower is faster for this task.** Each program produces a CPU-readable 960 × 600 RGBA image. Two reference frames per scene must match the expected checksums. The 125 samples are means of 16 frames each, so these percentiles smooth over individual stalls.

This suite exercises Nuski's software fallback, QPainter on QImage, Slint's software renderer, a specialized ImGui CPU backend and Tauri Canvas 2D with readback. Use it for headless rendering and readback costs. Hardware-accelerated desktop applications take the paths above.

<!-- benchmark-results:start -->

**[macOS](benchmarks/results/macos-arm64.json)** 27.3.1 · Apple M4 · arm64 · AppleClang-21.0.0.21000503 · WebView 22626.1.17.11.7 · 2026-12-31 UTC

| Framework | 60 tiles | 320 bars | 960 tiles |
| --- | ---: | ---: | ---: |
| Nuski 1.3.0 | 86.5 / 142.6 | 145.2 / 153.4 | 110.8 / 112.9 |
| Qt 6.12.1 | 59.4 / 71.1 | 152.4 / 153.7 | 70.6 / 71.8 |
| Slint 1.19.1 | 75.2 / 76.4 | 207.9 / 210.3 | 354.6 / 397.1 |
| Dear ImGui 1.93.1 | 178.9 / 181.8 | 209.4 / 225.7 | 165.2 / 179.7 |
| Tauri 2.13.1 | 250.0 / 250.0 | 687.5 / 687.5 | 437.5 / 437.5 |

**[Windows](benchmarks/results/windows-x64.json)** 10.0.26300 · 12th Gen Intel(R) Core(TM) i5-12500H · AMD64 · MSVC-19.44.35230.0 · WebView 159.0.4402.78 · 2026-12-31 UTC

| Framework | 60 tiles | 320 bars | 960 tiles |
| --- | ---: | ---: | ---: |
| Nuski 1.3.0 | 145.0 / 195.1 | 247.2 / 266.0 | 303.9 / 321.0 |
| Qt 6.12.1 | 142.1 / 150.2 | 651.6 / 688.1 | 287.1 / 305.0 |
| Slint 1.19.1 | 170.4 / 180.2 | 449.0 / 462.3 | 992.0 / 1,019.8 |
| Dear ImGui 1.93.1 | 152.3 / 155.5 | 236.7 / 242.6 | 313.0 / 320.7 |
| Tauri 2.13.1 | 787.5 / 1,587.5 | 956.2 / 1,731.3 | 1,062.5 / 3,218.8 |

#### What changed in the software renderer

For one- and two-pixel spans Nuski now stores the pixels directly. A single-threaded full redraw of opaque, pixel-aligned rectangles also skips tile binning. The table shows earlier → current median µs per frame. These are separate runs on the same hosts. Changes in system load can affect the difference.

| Earlier report | 60 tiles | 320 bars | 960 tiles |
| --- | ---: | ---: | ---: |
| [macOS](benchmarks/results/baseline/macos-arm64.json) | 121.9 → 86.5 | 344.0 → 145.2 | 181.3 → 110.8 |
| [Windows](benchmarks/results/baseline/windows-x64.json) | 228.9 → 145.0 | 1,214.6 → 247.2 | 472.2 → 303.9 |

### Nuski application workloads

Median µs per operation across 25 iterations of [bench_nuski](tests/bench_nuski.cpp). These are separate Nuski-only tests. The list, table and chart timings stop at draw-list generation. The 1080p tests render pixels and verify matching full and incremental output.

| Operation | macOS | Windows |
| --- | ---: | ---: |
| 1080p software redraw, 8 workers | 178.7 | 707.6 |
| 1080p incremental hover update, 8 workers | 45.0 | 77.1 |
| Warm 1,000-widget frame | 28.2 | 81.1 |
| Change one label in that tree | 321.6 | 565.6 |
| Scroll a 100,000-item list | 7.7 | 23.5 |
| Scroll a 100,000-row table | 26.3 | 80.9 |
| 100,000-point chart, M4 and LTTB reductions | 1,357.4 | 2,252.2 |
| Audit 500 labels | 92.4 | 225.0 |

<!-- benchmark-results:end -->

### Linux executable sizes

The [Release LTO size report](docs/assets/linux-binary-sizes.json) records GCC 16.2.1 on x86-64 before and after GNU `strip`. The 1.5 MiB limit applies only to the stripped `nuski_minimal` headless probe. Executable sizes exclude assets, system runtimes, Python and all peer programs. They do not measure installed application size.

<!-- binary-sizes:start -->

| Linux executable | Before strip | Stripped |
| --- | ---: | ---: |
| `nuski_minimal` | 1.32 MiB | 1.11 MiB |
| `nuski_managed_minimal` | 2.31 MiB | 1.92 MiB |
| `nuski_settings` | 3.80 MiB | 3.11 MiB |
| `desktop-nuski` | 2.26 MiB | 1.88 MiB |
| `compare-nuski` | 0.13 MiB | 0.10 MiB |
| `nuski_bench` | 3.52 MiB | 2.89 MiB |
| `nuski_gallery` | 3.99 MiB | 3.28 MiB |
| `nuski_gallery_apex` | 3.80 MiB | 3.15 MiB |

<!-- binary-sizes:end -->

## Build an application

Create `main.cpp` with a reactive counter. The state outlives the application and its widget callbacks. Each button click updates the label through a binding.

```cpp
#include <nuski/app/application.h>
#include <nuski/core/reactive.h>
#include <nuski/ui/dsl.h>
#include <string>

int main() {
    using namespace nuski;
    using namespace nuski::ui;
    Observable<int> count(0);
    auto caption = makeComputed([&] { return "Count " + std::to_string(count.get()); }, count);

    app::Application application;
    auto root = dsl::col(
        dsl::label().id("counter/value").bind(caption),
        dsl::button("Increment", ButtonVariant::Primary).id("counter/add")
            .onClick([&] { count.set(count.get() + 1); })
    ).gap(12.f).padding(20.f).build();
    if (!application.createWindow(std::move(root))) return 1;
    application.run();
}
```

Use this `CMakeLists.txt` for the released libraries. With an installed SDK, replace the block from `include(FetchContent)` through `FetchContent_MakeAvailable` with `find_package(Nuski 1.4 CONFIG REQUIRED COMPONENTS app)`.

```cmake
cmake_minimum_required(VERSION 3.24)
project(Counter LANGUAGES C CXX)
include(FetchContent)
FetchContent_Declare(Nuski
  GIT_REPOSITORY https://github.com/kuzkicom/nuski.git
  GIT_TAG v1.4.1)
set(NUSKI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(NUSKI_BUILD_GALLERY OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(Nuski)
add_executable(counter main.cpp)
target_compile_features(counter PRIVATE cxx_std_20)
target_link_libraries(counter PRIVATE Nuski::app)
```

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/counter
```

For multiple windows, dialogs and headless audits, follow the [application guide](docs/application.md) or [standalone settings project](docs/agent-quickstart.md#build-the-standalone-settings-example). Check the [compiler matrix and migration notes](docs/compatibility.md) and [verify downloaded SDKs](SECURITY.md#release-artifact-verification).

## Modules

Link the highest-level targets your application uses. CMake supplies their public dependencies. The [API specification](docs/nuski_api_spec.json) records declarations and owning headers for the 22 exported modules.

| Target | Responsibilities |
| --- | --- |
| `Nuski::app` | Managed windows, event dispatch, shared fonts, presentation and shutdown |
| `Nuski::core` | Signals, reactive data, tasks, event loops, files, processes, IPC, JSON and URLs |
| `Nuski::gfx` | Draw lists, text layout and shaping, fonts, atlases, image codecs, damage tracking and CPU rendering |
| `Nuski::window` | Native and headless surfaces, input, IME, clipboard, transfers and software presentation |
| `Nuski::gpu` | Vulkan, Metal and Direct3D 12 presenters with software fallback |
| `Nuski::ui` | Retained controls, flex and grid layout, virtual lists, tables, trees, animations and semantic snapshots |
| `Nuski::desktop` | Tray icons, notifications, external opening and D-Bus sessions |
| `Nuski::agent` | Semantic inspection, actions, screenshots, audits, visual diffs and trace replay |
| `Nuski::devtools` | Live inspector and frame profiler |
| `Nuski::a11y` | AT-SPI2, UI Automation and macOS accessibility bridges |
| `Nuski::i18n` | Translation catalogs, plural rules, message formatting and text direction |
| `Nuski::dock` | Split and tab workspaces, drag zones, transfers and saved layouts |
| `Nuski::canvas` | Canvas2D, ChartView, M4 and LTTB downsampling, QOI and JPEG |
| `Nuski::holo` | Scientific and geospatial views, 3D meshes, heightfields and drafting |
| `Nuski::editing` | UTF-8 selections, multi-caret edits, piece buffers, paging and checkpoints |
| `Nuski::richtext` | Document layout, editing, variable-height viewports and pagination |
| `Nuski::html` | HTML parsing and document views |
| `Nuski::pdf` | Vector PDF writing, metadata and compression |
| `Nuski::dialogs` | Appearance gallery, searchable preferences, and file, color and font pickers |
| `Nuski::store` | Transactions, snapshots, reactive prefix queries and a write-ahead log |
| `Nuski::net` | Nonblocking HTTP/1.1 and WebSocket clients with pluggable TLS transport |
| `Nuski::audio` | WAV decoding, mixing, native output and a headless backend |

## Build and verify this checkout

```sh
cmake --preset release
cmake --build --preset release --parallel 6
./build/release/nuski_settings
./build/release/nuski_gallery
./build/release/nuski_gallery_apex --headless-audit --export-pdf build/nuski_apex.pdf
./build/release/nuski_bench
./build/release/bench_nuski
```

Run Apex without flags for the interactive showcase and press F12 to inspect a live frame. The last two executables are the comparison GUI and the Nuski-only JSON microbenchmarks, respectively. See [presets](CMakePresets.json) and [test prerequisites](docs/testing.md) for the sanitizer, native and Release profiles.

```sh
python3 -m venv build/lint-venv
build/lint-venv/bin/python -m pip install -r requirements-lint.txt
python3 scripts/quality.py quick
python3 scripts/quality.py smoke
python3 scripts/quality.py all
```

### Scaffolding and automation

```sh
python3 scripts/nuski_scaffold.py new-app my_app --out ./my_app
python3 scripts/nuski_scaffold.py new-widget StatusCard --out ./my_app/widgets
python3 scripts/nuski_api.py --symbol dsl::col
python3 scripts/nuski_api.py --signals ToggleSwitch
python3 scripts/nuski_mcp.py --binary ./build/release/nuski_gallery_apex
```

The standard-library Python MCP server exposes observation, actions, audits, frame capture and session control. See [llms.txt](llms.txt), [the agent quickstart](docs/agent-quickstart.md) and [offline documentation](docs/reading-offline.md).

## Licensing and support

Copyright (c) 2026 Cyber System Technologies LLC.

Nuski is dual-licensed under [GPL-3.0-only](LICENSE) or [LicenseRef-Nuski-Commercial](legal/COMMERCIAL-EULA.md). See [commercial pricing and eligibility](COMMERCIAL-LICENSE.md), [checkout](https://kuzki.com/nuski/license), [support terms](SUPPORT.md) and the [per-path licensing map](LICENSING.md). The starter templates and documentation code snippets are MIT-0. The standalone API, MCP, scaffold and SDK verification scripts are MIT. Third-party data and optional benchmark dependencies retain their own terms.

## Contributing

Read [CONTRIBUTING.md](CONTRIBUTING.md) for testing, AI disclosure and the [individual](CLA.md) and [corporate](CORPORATE-CLA.md) contributor agreements. See [SECURITY.md](SECURITY.md) to report a security issue.
