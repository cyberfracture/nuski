# Testing Nuski

Run `python3 scripts/quality.py quick` while editing, then `python3 scripts/quality.py smoke` to exercise the main runtime paths. Run `python3 scripts/quality.py all` before a release. Use `-j 2` to limit build and test concurrency on a smaller machine.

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
  libwayland-client0 libxkbcommon0 libxcb1 fonts-dejavu-core xvfb xauth openbox x11-utils
```

## Pick a suite

| Profile | Checks |
| --- | --- |
| `quick` | API spec parity, licensing, source boundaries, test registration, tooling and hook tests, complexity ≤ 10 per function |
| `smoke` | Builds six focused tests for runtime, graphics, windows, UI, semantics and visual diffs |
| `sanitize` | Linux full suite with ASan, UBSan and leak detection. Sanitizer findings stop the affected test |
| `portable` | Full native RelWithDebInfo suite, including Windows, macOS and Linux Clang |
| `release` | Full Release LTO suite, source and installed SDK consumers and public header checks. Linux also checks ELF dependencies, size and performance |
| `all` | Quick checks, then the native suite (`sanitize` on Linux, `portable` elsewhere), then Release |

Build profiles treat warnings as errors. They use independent directories below `build/quality/`. Smoke shares its native build directory. Select a compiler before the first configure, for example `CXX=clang++ python3 scripts/quality.py portable`. Use a fresh build directory when switching compilers.

Linux CI uses `--strict` to require Wayland, X11, Vulkan parity and shader validation in full profiles. The display tests use private Wayland sockets and a virtual X server. Local runs report unavailable GPU and display tests as skips. Shader validation is registered when `glslc` and `spirv-val` are installed. Missing required tests, disabled tests and other skips fail the runner.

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

- **Window frames.** A private Wayland display checks xdg and KDE decorations, server refusals, frameless windows, protocol priority and configuration changes. Xvfb runs with and without Openbox to check when managed X11 can supply a missing system frame. The test reads frame extents, both parts of `WM_CLASS`, the process ID and the client machine on normal and frameless windows. It also checks that a large window icon survives transfer in multiple requests. Windows exercises system and frameless captions across repeated fullscreen transitions.
- **Editor rendering.** A fixed seed drives 500 edit steps with undo, redo, mixed writing directions and width and scale changes. Every frame must match the pixels of a freshly constructed editor. A failure reports the seed and step.
- **[Buttons](buttons.md).** `test_buttons` checks six styles across nine themes, two sizes, six states and four scales. It compares the rendered states, samples outline and focus ring edges, checks cached frames and drives keyboard, pointer and accessibility actions. `test_gpu_parity` compares a full button row against the software renderer across three themes and four scales. Run both with `ctest --test-dir build/quality/sanitize -R '^test_(buttons|gpu_parity)$' --output-on-failure`.
- **Showcases.** The Gallery walkthrough drives the Buttons tab through the headless bridge. The audit matrix covers four tabs, nine themes, four scales and three viewports for 432 cases. Apex runs every published theme across four widths, two heights, three scales and both text directions. Truncated sweeps fail. Apex also checks a fresh vector PDF, active and passive audits, dock restoration, WAL persistence and plural rules.
- **SDK consumers.** `fetchcontent_sdk` builds and runs the minimal UI and GPU app from a separate CMake project using the local checkout. It checks that a parent can turn off Release LTO and still compile with warnings as errors. `installed_sdk` installs into a temporary prefix with spaces, compiles every public header independently and builds and runs a scaffolded app against that installation.
- **Module boundaries.** The source checks reject circular includes between modules, direct inclusion of implementation files and test files missing from the CMake fragments.
- **Linux runtime.** The source checks inspect explicit `dlopen` calls. Release checks the LTO samples and a non-LTO `FetchContent` app with `readelf`. Running `ctest -R '^linux_runtime_contract$'` also builds the source consumer. The 1.5 MiB limit applies to a stripped copy of `nuski_minimal`. The [contract checks](../scripts/check_contracts.py) list the allowed libraries. On x86-64, GCC and Clang builds use TLS descriptors where available. Older compilers use the initial-exec TLS model, so link those libraries at program startup. For a plugin loaded later with `dlopen`, use a compiler that supports `-mtls-dialect=gnu2`.
- **Performance.** The serial Linux Release test compares medians from at least 25 samples in the same run. Steady editor frames, caret moves and appends must cost at most half a width reflow. Small damage must cost at most half a full repaint. Four times the narrow wrapping input must take at most eight times as long and stay below two seconds. Review the samples and the workload if a budget fails.
- **Shaders.** `python3 scripts/compile_shaders.py --check` requires exact output. CTest adds `--portable` so different compiler versions can validate both SPIR-V modules and verify the stored source, include and binary fingerprint. Regenerate deliberately with `python3 scripts/compile_shaders.py` after shader changes.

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
