# Building Apps with Nuski (Developer & AI-Agent Quickstart)

This guide covers **consuming Nuski** to build, test, and ship standalone C++20 desktop applications. For contributing back to the Nuski repository itself (complexity limits, API spec regeneration, internal invariants), see [AGENTS.md](../AGENTS.md) and [CONTRIBUTING.md](../CONTRIBUTING.md).

---

## 1. Prerequisites

- **C++20 compiler:** GCC 12+, Clang 16+, or MSVC 2022 (`19.34+`).
- **Build tools:** CMake `3.24+` and Ninja (recommended).
- **Python 3.10+** (standard library only) for `nuski_api.py`, `nuski_scaffold.py`, and `nuski_mcp.py`.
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
  GIT_REPOSITORY https://github.com/cyberfracture/nuski.git
  GIT_TAG        v0.3.0
)
set(NUSKI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(NUSKI_BUILD_GALLERY OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(Nuski)

add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE Nuski::ui Nuski::gpu Nuski::agent)
```

### Option B: Installed SDK Prefix (`find_package`)

```sh
cmake --preset release
cmake --build --preset release --parallel
cmake --install build/release --prefix ./nuski-sdk
```

Then configure your app with `-DCMAKE_PREFIX_PATH=/path/to/nuski-sdk` and:

```cmake
find_package(Nuski REQUIRED COMPONENTS ui gpu agent)
target_link_libraries(my_app PRIVATE Nuski::ui Nuski::gpu Nuski::agent)
```

---

## 3. Scaffold a Clean `MIT-0` Starter App

```sh
python3 scripts/nuski_scaffold.py new-app notes_app --out ./notes_app
python3 scripts/nuski_scaffold.py new-widget StatusCard --out ./notes_app/widgets
```

- Every generated file carries `SPDX-License-Identifier: MIT-0` so your application source code is cleanly yours.
- Run your app headlessly in any CI/cloud sandbox (no display server or GPU required):
  ```sh
  ./notes_app --headless-audit
  ```

### Window titles and dialogs

Give `WindowConfig::appId` a stable application identifier before creating the window. The starter uses the executable target name. Wayland receives the app ID directly. X11 uses it for both parts of `WM_CLASS` so the desktop can group windows even when their titles change.

Set `WindowConfig::title` before creating a native window and use `Window::setTitle()` for later changes. Decorated windows use the desktop's title bar on Windows, macOS, and managed X11. Wayland requests server-side decorations. When both displays are available, Nuski gives the compositor 250 ms to grant the request before trying a window manager on X11. A Wayland-only session follows the compositor's decision. Set `WindowConfig::decorated = false` for a frameless window.

Set `UiContext::window` to the host window. A `ModalDialog` used as the root or as the sole base content of a root `OverlayStack` uses the host's title bar and native close handling. A client-decorated host gets the fallback header. A dialog pushed onto the stack keeps its own content heading and dismiss action. Applications providing custom frames can check `Window::decorationMode()` at paint time.

For destructive actions, pass `ConfirmationKind::Destructive` as the fourth argument to `ConfirmDialog`. This gives Cancel initial focus and styles the confirmation as dangerous. See [Desktop buttons](buttons.md) for working examples of confirmation handlers, loading states and menu commands.

### Enabling GPU Presentation (`HybridPresenter`)

The minimal starter defaults to `SoftwarePresenter` so it runs reliably everywhere (including cloud sandboxes without GPU drivers). To enable single-draw-call Vulkan/Metal/D3D12 presentation with automatic software fallback:

1. Link `Nuski::gpu` in your `CMakeLists.txt`.
2. Include `<nuski/gpu/gpu_presenter.h>`.
3. Set `config.renderer = nuski::window::RendererPolicy::Auto;` and create the presenter with `nuski::gpu::createPresenter(window->surfaceHandle())`.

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
   - Obtain the matching commercial license tier (`$100` Founding Indie `0.x+1.x`, `$700/yr` Studio, `$2,500/yr` Business, `$10k+/yr` Enterprise) governed by [legal/COMMERCIAL-EULA.md](../legal/COMMERCIAL-EULA.md) at [https://cyberfracture.com/nuski/license](https://cyberfracture.com/nuski/license).
   - Preserve the **Unicode License v3** copyright and permission notice (`LICENSES/Unicode-3.0.txt` / `THIRD_PARTY_NOTICES.md`) in your app documentation or "About" / legal-notices screen.
3. **Test font exclusion (both tracks):** Never bundle `tests/fixtures/test_sans.ttf` in your production distribution unless you independently comply with SIL Open Font License 1.1 (`tests/fixtures/OFL-1.1.txt`).
