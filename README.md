# Nuski

A zero-third-party-library, GPU-first C++20 desktop application and UI framework built for speed, cross-platform native execution (Linux Wayland/X11, Windows, macOS), and agentic development.

## Architecture

Acyclic modular targets (`Nuski::*`):
- `nuski_core` — Signals/WeakRef, callback-sink EventLoop, ThreadPool, sorted-key Json, Url, NFA Regex, AtomicFile/FileLock/FileWatcher, IPC, Process, CliParser, ThemeTokens.
- `nuski_gfx` — 64-byte `DrawPrim` + `ClipRect` POD scene, shared `sdf_common.h`, in-house TTF/TTC/GPOS/CFF font engine, analytic scanline rasterizer, Skyline atlas with frame pinning, PNG/TinySVG codecs, deterministic `SoftwareBackend`.
- `nuski_window` — Native windowing & input (Linux runtime-`dlopen` Wayland/XCB/xkbcommon, Win32, Cocoa `.mm`, Headless), `NativeSurfaceHandle` POD, IME, clipboard, `ShmPresenter`.
- `nuski_gpu` — Single-draw-call SDF+atlas presenters (`Vulkan` 1.1, `Metal`, `D3D12`, `HybridPresenter`) with precompiled offline shaders.
- `nuski_ui` — Retained `Widget` tree, `FlexBox`/`Grid`/`OverlayStack` layout, focus/shortcuts, desktop controls, `VirtualList`, drag-reorder, menus, dialogs.
- `nuski_agent` — Headless virtual `AgentClock`, NDJSON-RPC 2.0 semantic tree & actionability driver, 6 automated visual/layout/WCAG/scroll-ownership audits.

## Build & Verify

```sh
cmake --preset sanitize
cmake --build --preset sanitize --parallel 6
cmake --build --preset sanitize --target complexity-lint
ctest --preset sanitize --output-on-failure
```

## License

**Proprietary — All Rights Reserved.** No permission is granted to any person or entity to use, copy, modify, or distribute this software without prior express written permission from the copyright holder. See [LICENSE](LICENSE).
