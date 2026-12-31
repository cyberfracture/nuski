# Benchmark Workbench

The [comparison runner](../scripts/benchmark.py) builds independent applications and measures callback intervals in visible windows by default. The [Windows GPU trace](#windows-gpu-trace) separates D3D12 drawing, frame readiness and submission. The [Metal suite](#metal-on-macos) measures GPU execution and presentation on macOS. The offscreen suite measures the cost of rendering into a CPU-readable buffer. The [native viewer](../src/workbench/main.cpp) uses Nuski for windows, file dialogs, controls, painting and charts. You can inspect any [published report](../benchmarks/results) without installing another toolkit.

The Windows and M4 reference runs use [commit 8cbe23a](https://github.com/kuzkicom/nuski/tree/8cbe23a9ecf46d2c2f80590bd0ac1e0efadeed63), measured during development of 1.4.0. Use that revision to match the recorded source fingerprint. The reports preserve the 1.3.0 version string that the programs returned at measurement time. New runs on the release tag will report 1.4.0 and a different source fingerprint.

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
$env:QSG_RHI_BACKEND = "d3d11"
python scripts/benchmark.py --all --run-only --gpu minimum-power --refresh-hz 165
```

On Windows, even the hidden Tauri probe needs an interactive [WebView2 desktop](https://learn.microsoft.com/en-us/troubleshoot/microsoft-edge/development/webview2-fails-as-system-user). If Windows reports an invalid window handle after a background build, run the probes from the signed-in desktop.

- `--build-dir PATH` selects a Ninja Release directory, defaulting to `build/compare`. Use a clean directory when changing toolchains or Qt kits. A desktop build prepares both protocols. An offscreen-only build can replace shared Rust binaries, so rebuild the desktop suite before switching back.
- `--rounds N` accepts 1–20. The five-framework comparison uses five rounds and the Windows pairs use six. `--jobs` affects compilation only. Each process runs alone. Repeat complete runs with separate `--output PATH` files when comparing small changes.
- `--available` uses the last build manifest, or existing recognized probes in a manually configured build. `--run-only --with qt` requires Nuski and Qt. `--all` requires all five. A missing executable, changed fingerprint, timeout, unsupported backend, mismatched surface or invalid sample fails the requested run. The output is replaced only once the entire suite passes.
- `--internal` appends [bench_nuski](../tests/bench_nuski.cpp) measurements after the comparison. These cover editor reflow, shaping, virtualized models, charts, storage and software damage tracking. Run `./build/compare/bench_nuski` for the complete standalone report.

### Windows D3D12 vs Qt Quick

![Nuski workbench showing 720 scrolling intervals per framework on Windows with D3D12](assets/windows-d3d12.png)

Choose **Iris Xe** or **RTX 3060** in NuskiBench, then **Qt D3D12** or **Qt D3D11**. Switching GPUs keeps the same scene and metric. Nuski uses D3D12 in all four reports. **All reports** → **Windows 5-way** opens the five-framework reference. All four paired reports share a source fingerprint and executable hashes. Each application starts first in three of the six rounds. One initial minimum-power launch reported a software backend. The suite rejected it before producing a pair. The completed minimum-power reports come from a fresh run with the same executables. All 24 subsequent startup checks, alternating between the two GPU preferences, submitted successfully on the expected adapters. We could not reproduce or isolate the original failure.

![P99 per launch for the 320 bars scene on Iris Xe](assets/windows-p99.png)

Choose **320 bars** → **P99** → **By run** to compare all six launches. On Iris Xe against Qt D3D12, Nuski’s P99 was 0.577 ms and its maximum was 1.751 ms. In the scrolling scene Nuski had a lower P99 than Qt (1.413 vs 2.137 ms) and a higher maximum (3.222 vs 2.974 ms). These statistics answer different questions. With 720 intervals, the nearest-rank P99 is the eighth slowest. For a single run of 120 it is the second slowest. Across the four primary pairs, Nuski had the lower P99 in 72 of 72 scene runs and the lower maximum in 62 of 72. Nine of the ten higher maxima were on the Iris Xe scrolling scene. A single frame can move the maximum while leaving P99 unchanged.

| GPU | Qt Quick D3D12 | Qt Quick D3D11 | Nuski only |
| --- | --- | --- | --- |
| Iris Xe | [Six rounds](../benchmarks/results/desktop/windows-qt-d3d12.json) | [Six rounds](../benchmarks/results/desktop/windows-qt-d3d11.json) | [GPU trace](../benchmarks/results/d3d12/windows-gpu.json) · [20 launches](../benchmarks/results/d3d12/windows-stability.json) |
| RTX 3060 Laptop | [Six rounds](../benchmarks/results/desktop/windows-rtx-qt-d3d12.json) | [Six rounds](../benchmarks/results/desktop/windows-rtx-qt-d3d11.json) | [GPU trace](../benchmarks/results/d3d12/windows-rtx-gpu.json) · [20 launches](../benchmarks/results/d3d12/windows-rtx-stability.json) |

Use an x64 developer PowerShell prompt with the Qt kit configured as above. Set the rate to match your monitor. Build once, let the machine cool, then leave the windows visible and unobstructed during measurement. The reference laptop used Qt 6.12.1 and 125% scaling. Use just one preference on a single-GPU machine.

```powershell
python scripts/benchmark.py --with qt --build-only
if ($LASTEXITCODE -ne 0) { throw "Build failed" }
$env:QSG_NO_VSYNC = "1"
Remove-Item Env:QSG_RENDER_LOOP -ErrorAction SilentlyContinue
foreach ($gpu in "minimum-power", "high-performance") {
    foreach ($api in "d3d12", "d3d11") {
        $env:QSG_RHI_BACKEND = $api
        python scripts/benchmark.py --run-only --gpu $gpu --with qt --rounds 6 --refresh-hz 165 --output "build/compare/$gpu-qt-$api.json"
        if ($LASTEXITCODE -ne 0) { throw "Comparison failed" }
    }
    python scripts/benchmark.py --run-only --gpu $gpu --rounds 20 --refresh-hz 165 --output "build/compare/$gpu-stability.json"
    if ($LASTEXITCODE -ne 0) { throw "Stability check failed" }
}
```

The preference controls DXGI enumeration and [Qt Quick adapter selection](https://doc.qt.io/qt-6/qquickgraphicsdevice.html#fromAdapter). Check the actual `api`, `device` and `adapterId` in the two rows. The runner rejects different Direct3D adapter IDs within a comparison and changes across launches. The adapter ID is local to the running system. Both preferences may resolve to the same hardware. The preference does not pin Slint, Dear ImGui or the Tauri WebView. In NuskiBench the two reference buttons request minimum power and high performance respectively for Windows **Run desktop** and **Run trace**. The resulting report shows your actual device.

The [D3D12 planner](../src/gpu/d3d12_rects.h) uses the last eligible full-window opaque fill as the background. Dense, disjoint tiles can cover the target in one pass by extending adjacent cells into empty space. For dense, narrow vertical fills it builds one 16-byte record per physical column with the two edge colors, interior color and row bounds. A single triangle covers the viewport. Fractional edges retain the signed-distance coverage and byte rounding of the general shader. The decision uses geometry, opacity and clipping. It works for changing data and does not depend on scene names or fixed colors.

Fills sharing edge pixels fall back to ordered draws. Rounded rectangles, transforms, gradients, partial clips, text and images use the general shader. Small glyph and sprite updates share up to 64 KiB of mapped upload space per command slot. The presenter reuses a slot only after its fence completes. Larger updates use temporary buffers. [Hardware tests](../tests/test_gpu_parity.cpp) check fractional edges, gaps and repeated atlas writes against reference pixels.

### Sustained Windows runs

**Choose All reports → Sustained** and select the NVIDIA recording. Choose **960 tiles → P99 → Find peak** to inspect launch 22, cycle 3, callback 1,238. The peak is 597.398 ms. The P99 for this scene is 0.627 ms. Only 13 of its 20,730 intervals exceeded one refresh period, so P99 misses every one of those stalls. Use **Reset zoom** to see all samples, or **By run** to compare the percentile in each launch.

![NuskiBench with two RTX 3060 stalls in the same scrolling cycle](assets/windows-sustained.png)

The [Iris Xe](../benchmarks/results/d3d12/windows-continuous.json) and [RTX 3060](../benchmarks/results/d3d12/windows-rtx-continuous.json) recordings each include 18 windows, with three possible starting scenes and a 350 ms delay before application initialization in half the launches. Each combination ran three times. Every window repeated all three scenes eight times at 144 callbacks per scene. Each launch has 3,456 callbacks and 3,455 intervals. Only the first callback lacks a predecessor. Every other interval counts, including startup and transitions. An interval belongs to the scene that ends it.

The [results across all scenes](../README.md#sustained-rendering) show 24 RTX intervals over 400 ms in 12 of 18 launches. Those 24 intervals accounted for 12.08 s of the 39.40 s between first and last callbacks across all RTX launches. The same number of callbacks took 32.68 s on Iris Xe. The Iris Xe had one interval over the 6.06 ms display period and none over 400 ms. The short 20-launch check below used the ordinary benchmark with warmups and one cycle. The two experiments have different sampling windows. Neither measures the time a pixel became visible.

To reproduce, open an x64 Visual Studio developer PowerShell on a signed-in desktop with Git, Python, CMake and Ninja on PATH. Use the actual refresh rate. The [runner](../scripts/benchmark_continuous.py) applies a [probe patch](../scripts/continuous-probe.patch) to a temporary source copy, builds the normal Release D3D12 renderer with LTO, times the callbacks in memory and writes the data after the last callback. It leaves your checkout and the comparison executables intact.

```powershell
python scripts/benchmark_continuous.py --gpu both --refresh-hz 165
.\build\compare\nuski_bench.exe --report build/continuous/high-performance-continuous.json
```

Use `--gpu minimum-power` or `--gpu high-performance` for one preference. Check the adapter recorded in each file. Both requests can select the same GPU. The results go to `build/continuous/minimum-power-continuous.json` and `build/continuous/high-performance-continuous.json` by default. The viewer can open them on any OS. **Export CSV** saves all intervals in launch and callback order. **Find peak** isolates one continuous scene segment with the callback number on the x axis. The summary still uses all launches. This experiment has no process counters or other frameworks.

### Qt render loop check

Qt Quick recorded gaps over 400 ms on the RTX laptop. We repeated both RTX pairs with the [Qt basic render loop](https://doc.qt.io/qt-6/qtquick-visualcanvas-scenegraph.html#scene-graph-and-rendering) requested. Select **All reports** → **Qt basic D3D11** or **Qt basic D3D12** to open them. The controls are separate from the four primary reports. All samples remain in the files.

| RTX 3060 pair | Qt intervals over 400 ms in 2,160 | Nuski intervals over 400 ms in 2,160 |
| --- | ---: | ---: |
| [Default loop, D3D11](../benchmarks/results/desktop/windows-rtx-qt-d3d11.json) | 11 | 0 |
| [Basic loop, D3D11](../benchmarks/results/desktop/basic-windows-rtx-qt-d3d11.json) | 10 | 0 |
| [Default loop, D3D12](../benchmarks/results/desktop/windows-rtx-qt-d3d12.json) | 9 | 0 |
| [Basic loop, D3D12](../benchmarks/results/desktop/basic-windows-rtx-qt-d3d12.json) | 5 | 0 |

The zeroes in the Nuski column apply only to these short pairs. The [sustained run](#sustained-windows-runs) also found long gaps in Nuski on RTX. Qt gaps persisted with both settings. On D3D12, nine gaps in the default tile scene moved P99 to 496.21 ms. With the basic loop, five gaps left P99 at 4.20 ms. Both had a maximum over 500 ms. The callback data cannot attribute these gaps to Qt, the driver or the operating system. On Iris Xe neither framework saw gaps of this size.

As a sensitivity check, label a paired scene run as having a long gap if **either** program recorded an interval over 1.5 periods (9.09 ms at 165 Hz). In the 62 of 72 primary scene runs with no such gap, Nuski still had the lower P99 in all 62. The smallest difference was 6.0%. This check uses each launch’s original 120 samples. The tables above use the complete data, including the other ten scene runs.

After the build above, run this in a fresh developer PowerShell session. Use the same monitor rate as the primary pairs. The reference files use the `basic-` prefix to record this extra environment setting.

```powershell
$env:QSG_NO_VSYNC = "1"
$env:QSG_RENDER_LOOP = "basic"
foreach ($api in "d3d11", "d3d12") {
    $env:QSG_RHI_BACKEND = $api
    python scripts/benchmark.py --run-only --gpu high-performance --with qt --rounds 6 --refresh-hz 165 --output "build/compare/basic-windows-rtx-qt-$api.json"
    if ($LASTEXITCODE -ne 0) { throw "Control run failed" }
}
Remove-Item Env:QSG_RENDER_LOOP
```

### Windows GPU trace

![Windows GPU time for three Nuski rendering paths](assets/windows-gpu.png)

Choose **GPU trace** to open the selected adapter’s instrumented D3D12 report on any OS. It compares three ways to render the same Nuski scenes. **Automatic** lets the presenter choose a path. **Plain fills** folds opaque backgrounds into the clear and enables the rectangle shader. **General shader** disables both optimizations. The automatic path can use the column shader for bars and the cell shader for tiles.

On Windows, choose **GPU trace** → **Run trace** to collect a local report. The first build needs the x64 developer environment. You can also build there once, then measure from the logged-in desktop. The [trace runner](../scripts/benchmark_d3d12.py) checks the source and executable hashes before reusing a build. Rebuild after changing the measured sources.

```powershell
python scripts/benchmark_d3d12.py --build-only
python scripts/benchmark_d3d12.py --run-only --gpu minimum-power
.\build\compare\nuski_bench.exe --report build/d3d12-compare/d3d12.json
```

Use `--gpu high-performance` for the other preference. Save the first report with `--output` if you want to keep both. The default three rounds rotate the starting path. Every launch measures 120 samples after 24 warmup frames per scene. The separate build uses `NUSKI_D3D12_PROBE=ON`. It rejects incomplete frames, missing timestamps, missing DXGI permits and a change of adapter, version or surface size. Keep the test window visible. The trace contains only Nuski frames.

| Chart | What one sample measures in microseconds |
| --- | --- |
| GPU draw | [D3D12 timestamps](https://learn.microsoft.com/en-us/windows/win32/direct3d12/timing) around drawing, including the render-target clear when used. Readback happens after the last submission completes. |
| DXGI wait | Elapsed time from the first check for a frame slot to the paint that acquires it. The event loop can process other work during this interval. |
| Present | Host time inside the DXGI `Present` call. |
| Interval | Time between consecutive submission callbacks, including any scheduling delay. |

**Median time in µs across three launches per path.** The first three timing columns measure GPU draw time. The remaining columns describe the automatic path only. Open the [Iris Xe](../benchmarks/results/d3d12/windows-gpu.json) or [RTX 3060](../benchmarks/results/d3d12/windows-rtx-gpu.json) trace for individual frames.

| GPU | Scene | General shader | Plain fills | Automatic | DXGI wait | Present | Interval |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Iris Xe | 60 tiles | 5,581.85 | 773.28 | 389.06 | 406.05 | 33.65 | 507.95 |
| Iris Xe | 320 bars | 6,405.44 | 668.12 | 344.32 | 337.75 | 28.70 | 460.90 |
| Iris Xe | 960 scrolling tiles | 5,930.57 | 1,096.67 | 498.70 | 465.20 | 35.00 | 621.20 |
| RTX 3060 | 60 tiles | 96.26 | 29.70 | 17.41 | 151.00 | 184.60 | 424.65 |
| RTX 3060 | 320 bars | 95.23 | 32.77 | 13.31 | 133.55 | 152.25 | 421.25 |
| RTX 3060 | 960 scrolling tiles | 102.40 | 32.77 | 23.55 | 153.80 | 132.45 | 418.20 |

For the bar scene the automatic path reduced median GPU draw time by 48.5% on Iris Xe and 59.4% on RTX relative to plain fills. On RTX the median interval moved from 461.75 µs to 421.25 µs. Checking only the shader time would overstate the improvement a caller sees.

The CPU and GPU overlap. Adding the four values would double-count work. An unusually long interval can coincide with a normal GPU draw. Inspect all four values from the same frame before attributing a spike to the shader. A separate Qt comparison has different launches, so a frame number from that comparison cannot identify a frame in this trace.

Choose **Iris Xe** → **GPU trace** → **960 tiles** → **Interval** → **Find peak**. In the [recorded peak view](assets/windows-peak.png) the Automatic path took 8.247 ms between callbacks on run 3, sample 25. The elapsed wait for DXGI readiness was 7.982 ms. The GPU draw took 0.504 ms, close to its 0.499 ms median. The host spent 0.056 ms inside `Present`.

Three of the 360 Automatic scrolling intervals exceeded 2 ms. Each had a slot wait of at least 1.970 ms, with GPU draw times between 0.497 and 0.505 ms. These samples identify where the time elapsed. They cannot distinguish a late signal from a delayed wake or other work on the window thread. On the RTX the longest Automatic tile interval (2.064 ms) included 1.308 ms inside `Present` and a 0.017 ms GPU draw.

To locate the longest bar interval in the paired comparison, choose **Iris Xe** → **Qt D3D12** → **320 bars** → **Find peak**. Nuski’s [1.751 ms peak on run 1, sample 4](assets/windows-qt-peak.png) stayed below one refresh period at 165 Hz. That comparison records callback times only. It cannot establish which part of the frame took longer.

**20-run check** opens the selected GPU’s separate stability report. Use the ordinary comparison build and omit `--with qt` as in the example above. All 7,200 intervals on each adapter stayed below one refresh period in these checks. The instrumented trace uses a different executable and independent launches.

To check responsiveness separately from frame timing, build `test_win32_frame` in the Windows comparison directory and run it on a signed-in desktop.

```powershell
cmake --build build/compare --target test_win32_frame
ctest --test-dir build/compare -R '^win32_frame$' --output-on-failure
```

The [native test](../tests/test_win32_frame.cpp) holds a semaphore and a fence event while posting keyboard input, other work and a timer. It checks that each wake consumes a single permit, closing a window removes the pending wait and one window can make progress independently of another. This test uses controlled signals, so its duration is unsuitable for comparing renderers.

## Explore the charts

![Windows bar scene with five desktop traces and P95 callback intervals](assets/windows-bars.png)

Start `nuski_bench` without arguments to see the Windows and M4 shortcuts. A local `desktop.json` in the build directory opens first when present. Otherwise the viewer opens the first available reference, starting with the Windows D3D12 pair. The report menu also includes the five-framework references, local `comparison.json`, published offscreen results, `build/d3d12-compare/d3d12.json` and `build/metal-compare/metal.json` when present. Passing `--report FILE` limits the viewer to the supplied files. Use **Open report** to add a file while keeping the shortcuts.

- **Cadence** displays milliseconds between callbacks. The rows keep a fixed order. Choose median, P95 or P99 to scale the bars, and switch scenes to see how the traces change.
- **Process** compares launch to first callback, active CPU and resident memory across the entire desktop run. Each bar shows the median across processes for the chosen metric. The history below continues to display the selected scene. Missing counters appear as `n/a`.
- **Metal** compares GPU duration, time on the host, drawable acquisition and frame age. All platforms can open these reports. On macOS **Run Metal** builds and runs both renderers and replaces the local Metal report.
- **Offscreen** sorts the bars from shortest to longest by the selected percentile of batch averages, in microseconds per frame.
- **Sample history** uses sample index as its horizontal axis. Programs run sequentially. Their samples with the same index were collected at different times. Hover for values, scroll to zoom, drag to pan or choose **Reset zoom**. Isolate one framework to see its timing point and a refresh-period reference when a rate was supplied.
- **By run** plots the chosen percentile for each launch in a multi-run desktop report. The table keeps the pooled values. Select **Samples** to restore the raw trace. **Find peak** always switches back to samples before zooming.
- **Find peak** zooms to the highest value of the selected series in a desktop or D3D12 report. The initial series is Nuski for desktop and Automatic for the GPU trace. Choose a different series in the chart filter to examine its peak. The status line gives the launch, sample within that scene and x coordinate, all starting at one. On a GPU trace it also shows all four measurements for that frame. **Reset zoom** restores the full series.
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

On this M4, the optimized three-drawable path used less median GPU time than three-drawable ImGui in all five rounds of each scene. Packing has a host cost. For scrolling its median was 160.02 µs versus 136.31 µs for the general shader and 184.81 µs for ImGui. Its P99 was 276.96 µs versus 238.71 µs and 259.67 µs respectively. Compare distributions across independent launches, since frames within a launch are correlated. With two drawables, Nuski’s median GPU times were lower across all three scenes. Its GPU P99 for bars and scrolling was higher than ImGui’s. The experiment covers solid graphics at this display rate. It cannot predict the cost of a text editor or end-to-end input latency.

### Desktop cadence

The Windows and Mac desktop and pixel reports share the source fingerprint of the dedicated Metal and D3D12 comparisons. Each experiment has independent launches. The desktop and pixel programs run in separate processes. Their timing endpoints differ.

The reference M4 used a 1920 × 1080 display at 60 Hz. The Windows laptop reported 1920 × 1080 at 165 Hz on Intel Iris Xe and also had a GeForce RTX 3060 Laptop GPU. In the Windows five-way run, Nuski D3D12 and Qt Quick D3D11 both reported the same Iris Xe adapter ID. The Slint, OpenGL ImGui and WebView probes have no equivalent adapter identification.

The [desktop runner](../scripts/benchmark_desktop.py) records 24 warmup callbacks and 120 individual intervals per scene. Phase advances from 0 to 143 and resets between scenes. Timing starts from the last warmup callback. Five rounds yield **600 intervals per toolkit per scene**. No screenshot, hash, GPU readback or explicit GPU completion fence is added to the timed workload. Normal presenter synchronization stays enabled.

| Probe | Timing point and checks |
| --- | --- |
| [Nuski](../benchmarks/desktop/nuski.cpp) | `WindowSession::onFrame` after a successful, recorded GPU submission on an exposed window. Rejects software fallback, skipped submissions and backend changes. |
| [Qt Quick](../benchmarks/peers/desktop_qt.cpp) | Delivery of `frameSwapped` on the GUI thread after the rectangle nodes have updated. Requires an exposed window and a supported graphics API. |
| [Slint](../benchmarks/slint/src/desktop.rs) | `AfterRendering` for the requested scene and phase, using Winit and FemtoVG with native OpenGL. |
| [Dear ImGui](../benchmarks/peers/desktop_imgui.cpp) | Return from `glfwSwapBuffers` with requested interval one and the standard OpenGL 3 backend. Rejects iconification and known software GL renderer names. |
| [Tauri](../benchmarks/tauri/ui/probe.js) | `performance.now()` after Canvas 2D drawing inside `requestAnimationFrame`. A visible frameless WebView keeps the full content area. No per-frame readback or RPC. |

The runner requires stable, equal physical framebuffer sizes. The OS scale can make the physical surface larger than the logical area. A graphics API name alone cannot establish hardware acceleration in every driver or WebView. The desktop probes share geometry, with no pixel-equivalence guarantee across APIs. These scenes stress drawing and scheduling. They contain no text editing, input dispatch workload or application data model.

**Interpret the interval in the context of its callback.** A buffered submission can run ahead of scanout. Backpressure can block a later frame. Multiple callbacks can fall within one refresh. Both the Windows five-framework and paired Qt runs use three flip buffers and two command slots, with a [DXGI frame latency waitable object](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_3/nf-dxgi1_3-idxgiswapchain2-getframelatencywaitableobject) where supported. Nuski requests [DXGI interval zero](https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgiswapchain-present), a bounded frame ring and no tearing flag. Newer work can supersede a queued frame. This avoids an observed quarter-second queue stall on the test laptop. Keep the desktop compositor and driver configuration in mind when comparing with GLFW or Qt. Use a system presentation trace or external capture to study actual display latency.

The median averages the middle pair. P95 and P99 use 1-based nearest ranks rounded up. `maxUs` keeps the largest interval. `callbacksPerSecond` is the reciprocal of the mean interval in seconds. When `--refresh-hz` is supplied, `longIntervals` counts samples strictly above 1.5 nominal periods. An evenly paced 60 Hz callback stream will exceed this threshold on a 165 Hz panel. A burst of callbacks can also hide a presentation stall. Read this count alongside the trace. It cannot count dropped display frames. Every sample, including outliers, stays in the JSON.

### Launch, CPU and memory

![Main-process CPU usage, startup, and resident memory on Apple M4](assets/benchmark-process.png)

A parent timer starts before process creation and ends when it reads the first callback marker. This includes scheduling, setup, pipe delivery and, for Tauri, IPC. File and shader caches can persist between launches. The parent samples the main PID at the first callback, after all scenes and roughly one second later while the window remains open and animation has stopped.

Active CPU is `100 × activeCpuMs / activeWallMs`, where 100% represents one busy logical core. The interval includes scene transitions and remaining warmup frames. RSS is the end-of-animation resident set or Windows working set. `idleCpuMs` and `idleWallMs` describe the short idle sample. CPU clocks use Linux process ticks, Windows process times or [Darwin task counters](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/kern/bsd_kern.c) converted with the hardware timebase. Sparse sampling and OS timer granularity limit accuracy.

**Main PID only.** A zero reading for the Tauri host can occur even while its WebView renderer is busy. The process counter can also miss work below its time resolution. Helper processes, including WebView renderers and GPU services, are excluded. Treat these as diagnostics of the host process. Comparing total application CPU or memory would require counting the whole process tree and accounting for shared pages.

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
- [`nuski.continuous.v1`](#sustained-windows-runs) stores physical adapter identity, source, patch and executable fingerprints, scene rotation, delay and chronological `intervalsUs` for each launch. The global launch IDs follow the schedule for both preferences. In CSV, launch, cycle and callback start at one. Phase runs from 0 through 143.
- [`nuski.d3d12.v1`](#windows-gpu-trace) stores timing data in `frames.<path>.<scene>` in launch order. Each sample contains the GPU draw, elapsed time to DXGI readiness, time inside Present and callback interval in microseconds. The trace includes the instrumented executable hash and the source fingerprint used by the standard suite. The viewer checks the columns and sample counts and recalculates the percentiles from the individual frames.
- `nuski.desktop.v1` keeps the API, timing point, requested pacing, executable fingerprint, logical and physical size, refresh rate and per-process samples. `rows.<framework>.samples.<scene>.us` holds individual intervals in microseconds, concatenated in round order. The workbench converts to milliseconds for display.
- `nuski.offscreen.v1` keeps the phase checksums and batch parameters. The same `us` field holds means of 16 frames, in microseconds. The workbench checks the protocol and recomputes percentiles before drawing either kind of report.

`sourceSha256` covers selected source files, headers, shaders, build definitions, comparison runner, Rust lockfile and primary internal benchmark sources with normalized line endings. The desktop and offscreen builds create a manifest of measured program hashes per suite. A subsequent run checks the selected executables and source fingerprint against that manifest. Manually configured builds without manifests are marked `verifiedBuild: false`. The hashes do not identify every installed library, compiler flag or OS setting. Use a fresh directory before publishing.

For a new Metal reference, save a complete five-round run as `benchmarks/results/metal/macos-arm64.json`. Check per-launch medians, startup counters, device and surface consistency, frame receipts and the prose alongside the generated tables.

For the [Windows Qt comparison](#windows-d3d12-vs-qt-quick), use the eight primary filenames and the two additional [Qt render loop checks](#qt-render-loop-check) above. Save each pair under `benchmarks/results/desktop/` and the corresponding trace and stability check under `benchmarks/results/d3d12/`. Also run the [sustained test](#sustained-windows-runs) with `--gpu both` and copy its two outputs there as `windows-continuous.json` and `windows-rtx-continuous.json` respectively. Record both GPUs without rebooting between runs. The table generator checks host, display, source and ordinary executable hashes, verifies a separate instrumented executable, and requires two distinct adapters. Check the per-launch medians and P99 values and refresh the workbench screenshots and peak examples.

To refresh the five-way [reference set](../README.md#measured-results), use one source revision on each physical host and run both five-round commands above with the display rate supplied for desktop and `--internal` on the offscreen run. Review logs and metadata. Use the filenames `macos-arm64.json`, `windows-x64.json` and `linux-x64.json` under `benchmarks/results/desktop/` for visible runs and `benchmarks/results/` for pixel runs. Keep busy-host data under `provisional/`. The `baseline/` reports predate the narrow-span and tile-binning fixes. They used the same offscreen protocol in this development checkout. They are historical observations and carry a different source fingerprint. Refresh `docs/assets/linux-binary-sizes.json` from `build/quality/release/binary-sizes.json` after the Linux runtime contract passes.

```sh
python3 scripts/benchmark_tables.py
python3 scripts/benchmark_tables.py --check
./build/compare/nuski_bench --report benchmarks/results/desktop/macos-arm64.json \
    --screenshot docs/assets/benchmark-workbench.png --headless-audit
```
