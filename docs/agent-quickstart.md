# Building Apps with Nuski (Developer & AI-Agent Quickstart)

This guide covers **consuming Nuski** to build, test, and ship standalone C++20 desktop applications. For contributing back to the Nuski repository itself (complexity limits, API spec regeneration, internal invariants), see [AGENTS.md](../AGENTS.md) and [CONTRIBUTING.md](../CONTRIBUTING.md).

---

**Nuski v1.3.0** is shipped across all 22 exported modules (including `Nuski::editing`, `Nuski::audio`, and `Nuski::holo`) with active `1.x` source compatibility. The `FetchContent` and `find_package` examples below target `v1.3.0`; see the [migration guide](compatibility.md#migration-from-07-to-10) when upgrading from `0.x`.

Moving an existing desktop client? Follow the [Qt Widgets migration guide](qt-migration.md) for a source inventory, widget mappings and release checks.

## 1. Prerequisites

- **C++20 compiler:** GCC 12+, Clang 16+, or MSVC 2022 (`19.34+`).
- **Build tools:** CMake `3.24+` and Ninja (recommended).
- **Python 3.10+** (standard library only) for `nuski_api.py`, `nuski_scaffold.py`, `nuski_mcp.py` and `verify_sdk.py`.
- **Fonts in minimal containers / CI:** Windowed and headless apps load a system UI font via `nuski::gfx::defaultSystemFont()`. In bare Linux Docker containers, install at least one TrueType font package (e.g., `fonts-liberation` or `fonts-dejavu-core`) so font discovery succeeds.

---

## 2. Integrate Nuski into Your Project

### Option A: CMake `FetchContent` (Zero Manual Install)

```cmake
cmake_minimum_required(VERSION 3.24)
project(my_app VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(Nuski
  GIT_REPOSITORY https://github.com/kuzkicom/nuski.git
  GIT_TAG        v1.3.0
)
set(NUSKI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(NUSKI_BUILD_GALLERY OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(Nuski)

add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE Nuski::app Nuski::agent)
```

### Option B · Installed SDK (`find_package`)

Choose a ZIP from the [distribution matrix](compatibility.md#compiler--distribution-compatibility-matrix). Follow the [offline verification instructions](../SECURITY.md#release-artifact-verification) with a trusted standalone `verify_sdk.py` and signer list. Extract the verified ZIP into `./nuski-sdk`. The release team uses `scripts/sign_sdk.py` to sign artifacts and `scripts/run_clean_machine_verify.py` for [clean-machine testing](testing.md#release-artifact-checks).

To make your own ZIP from a checkout, run these commands at the repository root and extract the archive from `build/sdk/packages` into `./nuski-sdk`.

```sh
cmake --preset sdk
cmake --build --preset sdk --parallel 2
python3 scripts/package_sdk.py build/sdk
```

Pass the SDK prefix to CMake as shown below. In an existing CMake project, link the application and agent targets with these lines.

```cmake
find_package(Nuski 1.0 CONFIG REQUIRED COMPONENTS app agent)
target_link_libraries(my_app PRIVATE Nuski::app Nuski::agent)
```

Use `<nuski/core/version.h>` to compare `nuski::core::version()` with `nuski::core::runtimeVersion()` if headers and linked libraries may come from different installations.

### Build the standalone settings example

The SDK contains the `examples/settings` CMake project. From the directory containing `nuski-sdk`, build and audit it without a Nuski checkout.

```sh
cmake -G Ninja -S nuski-sdk/share/nuski/examples/settings -B build/settings \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$PWD/nuski-sdk"
cmake --build build/settings --parallel 2
./build/settings/nuski_settings --headless-audit
```

For a source checkout, change the source directory after `-S` to `examples/settings` and keep the same SDK prefix.

---

## 3. Scaffold a Clean `MIT-0` Starter App

After extracting the SDK, run these commands from the directory containing `nuski-sdk`. The generated sources carry `SPDX-License-Identifier: MIT-0`. The final command checks the app without a display server or GPU.

```sh
python3 nuski-sdk/share/nuski/scripts/nuski_scaffold.py new-app notes_app --out ./notes_app
python3 nuski-sdk/share/nuski/scripts/nuski_scaffold.py new-widget StatusCard --out ./notes_app/widgets
cmake -G Ninja -S notes_app -B notes_app/build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$PWD/nuski-sdk"
cmake --build notes_app/build --parallel 2
./notes_app/build/notes_app --headless-audit
```

From a source checkout, you can also run the scaffolder at `scripts/nuski_scaffold.py`. On Windows use a Visual Studio developer shell and run `notes_app\build\notes_app.exe --headless-audit`.

### Window titles and dialogs

Give `WindowConfig::appId` a stable application identifier before creating the window. The starter uses the executable target name. Wayland receives the app ID directly. X11 uses it for both parts of `WM_CLASS` so the desktop can group windows even when their titles change.

Set `WindowConfig::title` before creating a native window and use `Window::setTitle()` for later changes. Decorated windows use the desktop's title bar on Windows, macOS, and managed X11. Wayland requests server-side decorations. When both displays are available, Nuski gives the compositor 250 ms to grant the request before trying a window manager on X11. A Wayland-only session follows the compositor's decision. Set `WindowConfig::decorated = false` for a frameless window.

Set `UiContext::window` to the host window. A `ModalDialog` used as the root or as the sole base content of a root `OverlayStack` uses the host's title bar and native close handling. A client-decorated host gets the fallback header. A dialog pushed onto the stack keeps its own content heading and dismiss action. Applications providing custom frames can check `Window::decorationMode()` at paint time.

For destructive actions, pass `ConfirmationKind::Destructive` as the fourth argument to `ConfirmDialog`. This gives Cancel initial focus and styles the confirmation as dangerous. See [Desktop buttons](buttons.md) for working examples of confirmation handlers, loading states and menu commands.

### Managed windows and presentation

The [application layer](application.md) owns the window callbacks, presenter and accessibility bridge. The starter uses `nuski::app::defaultWindowConfig()` for GPU-first presentation and automatic software fallback. Its `--headless-audit` path runs the same tree in software. To force software on a native window, set `config.renderer = nuski::window::RendererPolicy::Software`.

For a custom compositor, see [how to show an external image through a dock panel](desktop-foundations.md#show-an-external-image-through-a-dock-panel).

---

## 4. Zero-Hallucination API Discovery & MCP Loop

Before writing Nuski C++20 code, look up exact signatures and signals from the generated API spec:

```sh
python3 scripts/nuski_api.py --symbol UiContext --full
python3 scripts/nuski_api.py --symbol dsl::grid
python3 scripts/nuski_api.py --search ChartView
python3 scripts/nuski_api.py --signals Slider
```

### Wiring the 5-Tool MCP Server (`scripts/nuski_mcp.py`)

Any MCP-compatible AI coding client can launch a headless `--agent-stdio` Nuski binary (or attach to a live `--agent-socket` GUI app) to inspect the semantic tree, click/type deterministically, run WCAG contrast & layout audits, and diff screenshots:

```json
{
  "mcpServers": {
    "nuski": {
      "command": "python3",
      "args": [
        "scripts/nuski_mcp.py",
        "--binary",
        "./build/sanitize/nuski_gallery_apex"
      ]
    }
  }
}
```

Available MCP tools:
- `nuski_observe` (`snapshot`, `diff`, `query`, `node`, `perf`, `a11y`)
- `nuski_act` (`act`, `waitFor`, `advanceClock`, `configureView`)
- `nuski_audit` (`passive`, `active`, `sweep`)
- `nuski_frame` (`capture` with Set-of-Mark `<= 24`, `checkpoint`, `diff`, `drawDiff`)
- `nuski_session` (`status`, `restart`, `logs`, `traceStart`, `traceStop`)

---

## 5. Pre-Shipping Licensing Checklist

Before distributing compiled binaries of your application:

1. **Open-Source (`GPL-3.0-only`) track:**
   - Distribute your combined application under `GPL-3.0-only` with required copyright, modification, and warranty notices.
   - Provide complete **Corresponding Source** (including application source, Nuski source, editable shader sources, and build/install scripts) via a valid GPLv3 §6 mechanism (plus Installation Information where §6 requires it).
   - Include `THIRD_PARTY_NOTICES.md` and `LICENSES/Unicode-3.0.txt`.
2. **Closed-Source / Proprietary (`LicenseRef-Nuski-Commercial`) track:**
   - Obtain the matching commercial license tier (`$100` Founding Indie `0.x+1.x`, `$700/yr` Studio, `$2,500/yr` Business, `$10k+/yr` Enterprise) governed by [legal/COMMERCIAL-EULA.md](../legal/COMMERCIAL-EULA.md) at [https://kuzki.com/nuski/license](https://kuzki.com/nuski/license).
   - Preserve the **Unicode License v3** copyright and permission notice (`LICENSES/Unicode-3.0.txt` / `THIRD_PARTY_NOTICES.md`) in your app documentation or "About" / legal-notices screen.
3. **Test font exclusion (both tracks):** Never bundle `tests/fixtures/test_sans.ttf` in your production distribution unless you independently comply with SIL Open Font License 1.1 (`tests/fixtures/OFL-1.1.txt`).
