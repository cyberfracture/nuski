# Testing Nuski

Run `python3 scripts/quality.py quick` while editing, then `python3 scripts/quality.py smoke` to exercise the main runtime paths. Run `python3 scripts/quality.py all` before a release. Use `-j 2` to limit build and test concurrency on a smaller machine.

Set `NUSKI_JOBS=2` to limit the main build and CTest runs launched by the pre-push hook too. An explicit `--jobs` overrides that default. The standalone SDK and source consumer tests each use their own two-job build. Reserve timing comparisons for idle physical hosts.

For the [benchmark workbench](benchmarks.md), use a separate Release build. The normal suites exercise the native viewer, raw sample validation, pixel checks and CSV export without fetching any other toolkit. The optional five-toolkit suite defaults to visible windows. Run `python3 scripts/benchmark.py --all --internal --build-only` to stage both suites, then follow the [idle run instructions](benchmarks.md#run-a-comparison). Pass `--suite offscreen` to time CPU-readable images.

## One-time setup

Use Git, Python 3.10 or later, CMake 3.24 or later, Ninja and a C++20 toolchain. Install the pinned complexity linter into a local virtual environment. Nuski's Python tools otherwise use the standard library.

```sh
python3 -m venv build/lint-venv
build/lint-venv/bin/python -m pip install -r requirements-lint.txt
```

On Windows use a Visual Studio x64 developer prompt with the Windows SDK, including `fxc`. Use `python` and `build\lint-venv\Scripts\python.exe` for the two commands. On macOS use Xcode's command-line tools. The runner finds the virtual environment without activation. Set `NUSKI_LINT_PYTHON` to the absolute path of a different Python interpreter with the pinned linter if needed.

For a clean Ubuntu 24.04 host, install the following packages before setup. The Mesa software Vulkan driver lets parity tests run without a physical GPU.

```sh
sudo apt-get update
sudo apt-get install --no-install-recommends git python3-venv cmake ninja-build make \
  g++ clang binutils glslc spirv-tools libvulkan1 mesa-vulkan-drivers \
  libwayland-client0 libxkbcommon0 libxcb1 fonts-dejavu-core xvfb xauth openbox x11-utils \
  at-spi2-core libglib2.0-bin dbus-daemon
```

## Pick a suite

| Profile | Checks |
| --- | --- |
| `quick` | API spec parity and release compatibility, licensing, source boundaries, test registration, tooling and hook tests, complexity ≤ 10 per function |
| `smoke` | Builds six focused tests for runtime, graphics, windows, UI, semantics and visual diffs |
| `sanitize` | Linux full suite with ASan, UBSan and leak detection. Sanitizer findings stop the affected test |
| `portable` | Full native RelWithDebInfo suite, including Windows, macOS and Linux Clang |
| `release` | Full Release LTO suite, source and installed SDK consumers and public header checks. Linux also checks ELF dependencies, size and performance |
| `all` | Quick checks, then the native suite (`sanitize` on Linux, `portable` elsewhere), then Release |
| `desktop` | Separate Linux qualification with Kate, Dolphin, Openbox, KWin and IBus. All three cases must run |

Build profiles treat warnings as errors. They use independent directories below `build/quality/`. Smoke shares its native build directory. Select a compiler before the first configure, for example `CXX=clang++ python3 scripts/quality.py portable`. Use a fresh build directory when switching compilers.

Linux CI uses `--strict` to require Wayland, X11, AT-SPI, Vulkan parity and shader validation in full profiles. The display tests use private Wayland sockets and a virtual X server. Local runs report unavailable GPU, registry and display tests as skips. Shader validation is registered when `glslc` and `spirv-val` are installed. Missing required tests, disabled tests and other skips fail the runner.

After a full build, use [CTest labels](https://cmake.org/cmake/help/v3.24/manual/ctest.1.html) to repeat a group. CTest runs the last compiled binaries. Rebuild first after code changes.

```sh
cmake --build build/quality/sanitize --parallel 2
ctest --test-dir build/quality/sanitize --print-labels
ctest --test-dir build/quality/sanitize -L '^window$' --no-tests=error --output-on-failure
ctest --test-dir build/quality/sanitize -R '^editor_reflow$' --repeat until-fail:5 --output-on-failure
```

The groups are `core`, `graphics`, `window`, `ui`, `accessibility`, `agent`, `tooling`, `performance`, `gallery` and `release`. The `smoke` label spans six groups. See [the suite list](../tests/suites.cmake) for the mapping.

Use `python3 -m unittest discover` for the Python unit tests. The MCP integration tests look for Apex in the quality builds and the standard presets. They skip if no binary is built. Set `NUSKI_APEX_BIN` to test a specific executable. CTest always selects its own build and fails if the binary is missing.

## What the tests protect

- **Window frames.** A private Wayland display checks xdg and KDE decorations, server refusals, frameless windows, protocol priority and configuration changes. Xvfb runs with and without Openbox to check when managed X11 can supply a missing system frame. The test reads frame extents, both parts of `WM_CLASS`, the process ID and the client machine on normal and frameless windows. It reads the complete 128×128 icon. The window suite checks that the icon fits a single update when supported, and that smaller server limits produce a replacement followed by ordered appends. Windows exercises system and frameless captions across repeated fullscreen transitions.
- **Editor rendering.** A fixed seed drives 500 edit steps with undo, redo, mixed writing directions and width and scale changes. Every frame must match the pixels of a freshly constructed editor. A failure reports the seed and step.
- **[Buttons](buttons.md).** `test_buttons` checks six styles across nine themes, two sizes, six states and four scales. It compares the rendered states, samples outline and focus ring edges, checks cached frames and drives keyboard, pointer and accessibility actions. `test_gpu_parity` compares a full button row against the software renderer across three themes and four scales. Run both with `ctest --test-dir build/quality/sanitize -R '^test_(buttons|gpu_parity)$' --output-on-failure`.
- **Showcases.** The Gallery walkthrough drives the Buttons tab through the headless bridge. The audit matrix covers four tabs, nine themes, four scales and three viewports for 432 cases. Apex runs every published theme across four widths, two heights, three scales and both text directions. Truncated sweeps fail. Apex also checks a fresh vector PDF, active and passive audits, dock restoration, WAL persistence and plural rules.
- **Managed applications.** `test_application` exercises stale handles, shared text resources, input composition, queued text before close veto, resize, hide and restore, theme notifications and destruction with work pending. `settings_audit` audits the two-window document and settings workspace across keyboard shortcuts, menus, toolbars, command palette, semantic actions, live appearance sync, dirty close vetoes, reopening and clean quit without touching the host home directory. `test_settings_state` covers durable atomic settings and window-state persistence, sibling lock contention and conflict dialogs, read-only symlink/malformed/unsupported-schema handling, work-area clamping, plain UTF-8 document open/save limits, CRLF/pristine byte preservation, IME composition vetoes, and coordinated multi-window close/quit flows. All C++ headers and sources under `examples/settings/` are enforced by `scripts/lint_complexity.py` (`<= 10`).
- **Native transfers.** `native_transfer` uses two processes on a private Xvfb display or a named macOS pasteboard. It exercises UTF-8 text, HTML, PNG, rich fragments, local file URLs, preference order, replacement and stale tokens. On Windows, set `NUSKI_ISOLATED_CLIPBOARD=private` during configure and test to use a new noninteractive window station. The test fails if it cannot create or open the private station. Use `NUSKI_ISOLATED_CLIPBOARD=1` only on a disposable Windows runner whose clipboard may be overwritten. Ordinary Windows builds still test registration and native format handling.
- **SDK consumers.** `fetchcontent_sdk` builds the minimal example, the starter and settings with Release LTO disabled in a separate parent project. `installed_sdk` builds the test-free Release SDK, checks its ZIP and checksum, extracts it to a fresh directory with spaces, compiles every public header separately and exercises current and frozen consumers. CI retains these verified archives.
- **Module boundaries.** The source checks reject circular includes between modules, direct inclusion of implementation files and test files missing from the CMake fragments.
- **Linux runtime.** The source checks inspect explicit `dlopen` calls. Release checks the LTO samples and a non-LTO `FetchContent` app with `readelf`. It also checks that the fixed label and button example can validate UTF-8 without linking the Unicode normalization tables. Running `ctest -R '^linux_runtime_contract$'` also builds the source consumer. The 1.5 MiB limit applies only to a stripped copy of `nuski_minimal`. This probe renders a label and a button in a headless window using the low-level UI and GPU targets. The `binary-sizes.json` CI artifact records the compiler, architecture and sizes before and after stripping for each executable. Use `nuski_managed_minimal` for the same label and button with the managed application layer. It includes the native entry point and accessibility without linking `Nuski::agent`. The `nuski_settings` sample also exercises the preview window and auditing. Both managed measurements are informational. Compare the same executable, compiler, build flags and architecture across revisions. The [contract checks](../scripts/check_contracts.py) list the allowed libraries. On x86-64, GCC and Clang builds use TLS descriptors where available. Older compilers use the initial-exec TLS model, so link those libraries at program startup. For a plugin loaded later with `dlopen`, use a compiler that supports `-mtls-dialect=gnu2`.
- **Performance.** The serial Linux Release test compares medians from at least 25 samples in the same run. Steady editor frames, caret moves and appends must cost at most half a width reflow. Small damage must cost at most half a full repaint. Four times the narrow wrapping input must take at most eight times as long and stay below two seconds. Review the samples and the workload if a budget fails.
- **Shaders.** `python3 scripts/compile_shaders.py --check` requires exact output. CTest adds `--portable` so different compiler versions can validate both SPIR-V modules and verify the stored source, include and binary fingerprint. Regenerate deliberately with `python3 scripts/compile_shaders.py` after shader changes.

### Text input

`test_composition` sends queued input to single-line and multiline editors, a modal dialog and a command palette. It checks selection replacement, cancellation, undo boundaries, two-way binding and wrapped preview geometry. The same program runs against the extracted distribution SDK. On Linux `wayland_composition` connects the native client to a private protocol peer. On macOS `cocoa_ime` calls the native text input client on a hidden window. The Windows frame test checks cancellation messages and surrogate pairs. These checks exercise the adapters. Record actual keyboard and candidate-window behavior separately during desktop qualification.

The [text input guide](text-input.md) describes the behavior under test. `test_text_input` checks focus and window lifetimes, queue ordering, UTF-8 and UTF-16 positions, privacy transitions, editor structure and undo. It also exercises the Wayland state machine without a compositor. `wayland_privacy` observes the actual protocol requests while switching from public to inherited sensitive, password and read-only fields.

### Native desktop qualification

On Windows, `test_gpu_warp` explicitly creates a D3D12 WARP presenter in a test-only build. It compares all RGBA bytes against the general shader for 36 tile and bar scenes, including fractional edges. The normal `test_gpu_parity` continues to exercise the selected adapter. Run both with `ctest --test-dir build/quality/portable -R 'test_gpu_(warp|parity)' --output-on-failure`.

The normal suites drive two native accessibility windows on each platform. `test_atspi_desktop` starts a private X server, D-Bus and AT-SPI registry. `test_win32_accessibility` exercises UI Automation. `test_cocoa_accessibility` calls the native accessibility objects. The tests verify action results, protected fields and the surviving window after either close order.

On Windows and macOS, `native_peer` exchanges text, HTML, PNG and two Unicode file paths with a standalone platform client that links no Nuski code. It uses a private, noninteractive Windows station or a named macOS pasteboard. The Windows test also obtains the OS data object for OLE drop callbacks. `test_cocoa_drop` presents a simulated sender to a real Cocoa destination view. Both checks avoid moving the desktop pointer. Keep a hands-on check of outbound system drag sessions on the [release checklist](compatibility.md#candidate-checklist).

Run the following command on a Linux desktop equipped with the tools in the [XCB](../tests/desktop_interop/README-linux-xcb.md) and [Wayland](../tests/desktop_interop/wayland/README.md) guides.

```sh
python3 scripts/quality.py desktop --jobs 2
```

This opt-in profile creates isolated sessions, each with its own home and bus. `xcb_desktop` checks system decorations, exchange with Kate, and both directions of file dragging with Dolphin. `kwin_scale` checks four scale states over two virtual outputs. `kwin_ime` composes a character through IBus and verifies one edit and one undo. The runner treats missing tools or skipped cases as incomplete qualification. Find the JUnit report and synthetic Wayland traces in `build/quality/desktop/`. To enable the `interop` label in an existing Linux build, configure with `-DNUSKI_DESKTOP_INTEROP=ON`.

## Replay generated desktop tests

The `property` label runs three fixed seeds of 48 actions per suite plus a test of the reducer. Each failing sequence is replayed with fresh fixtures. The reducer removes blocks of actions, then single actions, keeping only trials that produce the same assertion. The failure prints the seed, the original sequence and a command for the reduced case. The `trace` suite also prints NDJSON for the fixture with the `edit` field and `save` button.

```sh
cmake --build build/quality/sanitize --target test_properties
ctest --test-dir build/quality/sanitize -L '^property$' --output-on-failure
build/quality/sanitize/test_properties trace "ttktberhc"
build/quality/sanitize/test_properties frames "awbhpsvijn"
```

| Suite | Actions |
| --- | --- |
| `frames` | Toggle captions `a b`, button variant `c`, theme `t`, pressed and hover states `p h`, gap `g`, wrapping `w`, disabled parent `d`, style `s`, width `x`, direction `r`, scale `l`, visibility `v`, font size `f`, sensitive data `u`, keyboard focus `j`, ID `i` or child membership `n`. |
| `trace` | Type `t`, go home `k` or end `e`, backspace `b`, click Save `c`, resize `r` or hover `h`. Compare the editor, caret, clicks and pointer capture with a model after each request. |
| `overlays` | Open a menu `m` or dialog `d`, press Down `n` or Escape `e`, or close the top layer `x`. |
| `docking` | Add or activate `a`, close `c`, move to the center `m`, left `l` or right `r`, or round-trip the layout `s`. |
| `drag` | Begin `b`, move `m`, release inside `r` or outside `x`, or cancel `c`. |
| `windows` | Open `o`, close `c`, create a popup `p` or dispatch pending events `f`. |

The frame test compares software pixels, draw-tag ownership and the accessibility tree against a newly constructed UI after each mutation and again after a warm replay. It compares node relationships by tree position because node IDs and revision counters are local to each fixture.

## Check incremental rendering

`UiContext::RenderFrame` can retain trees composed entirely of built-in `FlexBox`, `Label` and non-loading, unmasked `Button` widgets. Applications can keep assigning public fields directly. An unchanged frame skips layout and painting. Hover and color-only changes skip layout. A changed caption remeasures affected branches and their ancestors. Unchanged flex branches can keep their arrangement when the rectangle and clip still match. Semantic metadata updates can reuse the drawing. Paint-only changes skip snapshot collection if the semantic state is unchanged. A changed paint order or semantic ID rebuilds the draw tags. A viewport, font, atlas, theme or style change invalidates the affected cached drawing. In a mixed tree, custom widgets still receive their callbacks. Unchanged, eligible built-in leaves can replay their drawing after layout. The counters `reusedMeasurements`, `reusedArrangements`, `retainedSubtreeHits` and `semanticPasses` distinguish these cases.

Collect timing samples on an idle physical host. Avoid running builds or other CPU-intensive work during the comparison. A loaded developer machine can run functional checks separately. The 1,000-widget workload reports CPU frame preparation time. `widget_tree_1k_build` requires full cache hits, no layout passes or ordinary render-thread C++ heap allocations, and one copy of the primitive buffer per frame. `widget_tree_1k_mutation` edits one label every frame. The Release checks budget one layout pass, 76 ordinary allocations and two primitive buffer copies per mutation, averaged across at least 25 iterations. Each iteration must reuse at least 332 sibling arrangements and drawings on average. The short smoke run checks structural reuse and skips the allocation threshold while the snapshot pool is warming up. Allocation counts exclude explicitly over-aligned allocations and platform allocators. Primitive bytes cover retention and replay, excluding clip tables and renderer uploads.

For a timing comparison, collect three full Release LTO JSON reports per revision on the same physical builder using identical compiler and build options. Repeat separately on Windows and macOS. For example, save each run using `build/quality/release/bench_nuski > build/after-1.json`, then compare the two sets.

```sh
python3 scripts/compare_frames.py --before build/before-*.json --after build/after-*.json
```

The comparator checks the iteration count and final primitive count. It takes the median of each set of run medians and requires at least 20% lower mutation time with at most 5% higher unchanged time. Use `--min-gain 0` to guard an existing mutation baseline. Reports predating the dedicated mutation entry are accepted as baselines.

### Larger workloads (`large_workloads`)

`bench_nuski` also records four representative larger workloads under `large_workloads`: `table_model_100k` (100,000-row table build, scroll, sort, filter, shift-span selection, mutation, delayed 128-row pages, and scroll/selection anchor stability), `rich_editor_400_blocks` (400-block mixed document with headings, lists, links, inline images, and tables across initial layout, idle repaint, typing, backspace, caret movement, IME preedit, undo bursts, and resize/zoom), `plain_editor_4k_lines` (4,000-line wrapped editor across repaint, caret movement, append, mid-document insert, multi-edit, and resize), and `multi_window_4_shared_text` (four windows sharing one `TextResources`, measuring mutating window, idle sibling reuse, and multi-presenter atlas upload bytes). Each operation measures frame time (`p50_us`, `p95_us`), `layoutPasses`, `semanticPasses`, ordinary C++ `allocations`, `bytesAllocated`, `liveBytesDelta`, and `peakLiveBytesDelta` separately (verified by `test_bench_allocations`). Compare matched physical-host Release LTO reports with:

```sh
python3 scripts/compare_v07.py --before build/before-*.json --after build/after-*.json
```

## Desktop behavior and lifetime checks

`foundation_items` covers row identity, projection order, scroll anchors, shared selection and asynchronous page delivery. `foundation_tasks` checks progress, failure, cancellation and 256 generated teardown schedules. `foundation_actions` drives scoped shortcuts, a modal, an accessible click and undo/redo. [Desktop state and background work](desktop-foundations.md) describes the corresponding APIs.

`desktop_trace` replays a fixed editing and resize sequence against the same model on each platform. `foundation_stability` replaces the tree 5,000 times under pressure on a single atlas page, checking snapshot release, callback lifetimes, primitive counts, eviction and allocation failures. Run the extended 100,000-frame version with 10,000 headless windows under the sanitizers using the second command below.

```sh
ctest --test-dir build/sanitize -R '^(foundation_.*|desktop_trace|unicode_.*|api_compatibility)$' --output-on-failure
build/sanitize/test_foundations soak
```

## Release artifact checks

Nuski `v1.4.1` ships all 22 exported modules. Run these checks for every `1.x` release artifact from `v1.2.0` onward. Use the [compiler matrix](compatibility.md#compiler--distribution-compatibility-matrix) and retain the results with the [candidate checklist](compatibility.md#candidate-checklist).

1. [Package](compatibility.md#distribution-builds) the SDK, reference applications and source from the same revision. On the offline signing machine, maintainers use `scripts/sign_sdk.py` with `--write-sums SHA256SUMS` and `--verify-with release/allowed_signers` to sign all three archives and the manifest in one invocation.
2. Follow [Release Artifact Verification](../SECURITY.md#release-artifact-verification) for each archive on a clean host. For the SDK, add `--json` to the standalone `verify_sdk.py` command. Keep the report and check `consumers.starterPrefixA`, `consumers.relocatedToPrefixB`, `consumers.settingsPrefixB` and `consumers.sdk19ModPrefixB` (which verifies the 22-module standalone consumer in `tests/sdk_19mod`). A false consumer flag means that check did not pass or the example was absent. Require all four for GA and `1.x` release artifacts.
3. Confirm that the standalone `examples/settings` builds and passes `--headless-audit` after relocation. Check the public header sweep and compare the header and linked versions from `<nuski/core/version.h>`. Repeat on each native platform.

On Linux, prepare the Ubuntu 24.04 toolchain image once with rootless Podman and network access. Then place the signed files in `build/sdk/packages` and substitute the SDK filename below. The verification containers run without network access or a source checkout. They mount the artifacts, trusted verifier and signer list read-only.

```sh
python3 scripts/run_clean_machine_verify.py --prepare-image
python3 scripts/run_clean_machine_verify.py \
  --release-dir build/sdk/packages --archive nuski-1.0.0-linux-x86_64-gnu-13.2.0-release.zip \
  --allowed-signers release/allowed_signers --verifier scripts/verify_sdk.py --sums SHA256SUMS
```

The default matrix builds with GCC and Clang in C++20 and C++23 modes. Packaged demo audits run on the first combination.

## Public API and Unicode conformance

`scripts/check_api_compat.py` compares generated declarations with the [release fixtures](../tests/fixtures/README.md) starting at v0.2.2. It checks names, headers, bases, members, signatures, aliases, enum positions and struct field order. Each baseline has a reviewed-change list with exact replacements. Further changes to a replacement fail the check. Compile the [frozen consumers](compatibility.md#frozen-consumers) against the extracted SDK as well. In particular, check the original window overrides, input visitor and [historical exceptions](compatibility.md#historical-exceptions-for-older-consumers). Rebuild static consumers with a matching SDK and compiler.

The Unicode tests run all 91,707 bidirectional character cases, 766 grapheme cases and 19,338 line-breaking cases from the pinned [Unicode 17 UCD](https://www.unicode.org/Public/17.0.0/ucd/). They require zero failures and the expected number of cases. A failure reports the original UCD line number. The Python driver decompresses the local data and feeds the C++ binary without network access. For example, run `python3 scripts/unicode_conformance.py build/sanitize/test_conformance line`.

To regenerate the line-break, width and Indic tables, run `python3 scripts/gen_unicode_breaks.py build/ucd` with Unicode 17.0.0 data. Preserve its `emoji/` and `extracted/` directories. The existing Gurmukhi and Kannada conjunct handling and the Latin middle-dot separator are intentional desktop tailoring. The suites verify the published test vectors and separate regression tests cover the tailoring.

## Prevent regressions before a push

Enable the [pre-push hook](https://git-scm.com/docs/githooks#_pre_push) in each clone that should enforce the checks. If the repository already uses a hook manager, have it run `.githooks/pre-push` with Git's original input. Otherwise run the following command from the repository root.

```sh
git config --local core.hooksPath .githooks
```

Every outgoing branch or tag tip gets the quick checks and native suite. A push to `main` or a `v*` tag also runs Release. Equal trees run once with the stronger settings. A clean matching checkout can reuse its build. Other trees run in temporary directories with a separate index so local edits cannot hide a broken commit. Deletions and the CLA ledger branch are ignored. To undo the setting above, use `git config --local --unset core.hooksPath` if it still points to `.githooks`.

The [Quality workflow](../.github/workflows/quality.yml) also runs for pull requests, merge queues, branch pushes except the CLA ledger, version tags and manual runs. After the first successful run, require the **Nuski quality** status check in the GitHub ruleset for `main`. This gives reviewers a server-side check even when the local hook is absent or bypassed.

## Investigate a failure

Check the first failing command. The runner saves `build/quality/complexity.json`, JUnit XML and `Testing/Temporary/LastTest.log` under each build, and Linux Release writes `benchmarks.json`. The workflow retains reports for 14 days. If compilation fails before CTest starts, use the build log.

## Add a regression test

1. Reproduce the failure on the original code, then verify the fix with the same input.
2. Register the test in a [CTest fragment](../tests). For C++, name the `test_*.cpp` source in `add_executable` and the target in `add_test(NAME ... COMMAND target)`. For Python, pass the `test_*.py` path directly in `add_test`. The quick check follows this convention to detect tests that never run.
3. Include any new fragment in [suites.cmake](../tests/suites.cmake). Add required test names to [the runner](../scripts/quality.py) so an accidental removal fails the check.
4. Run the affected label and the full native suite before merging.
