# Building an application with Nuski

Use the template and SDK from the same checkout. The managed application target is available from v0.4.0. A standalone application can link only `Nuski::app`. The starter adds `Nuski::agent` for its command-line audit.

```cpp
#include <nuski/app/application.h>
#include <nuski/ui/dsl.h>
#include <iostream>

int main() {
    nuski::app::Application app;
    auto config = nuski::app::defaultWindowConfig();
    config.title = "Notes";
    config.appId = "notes";
    auto root = std::make_unique<nuski::ui::OverlayStack>();
    root->add(nuski::ui::dsl::label("Ready").id("notes/status").build());
    const auto handle = app.createWindow(std::move(root), config);
    if (!handle) {
        std::cerr << app.lastError() << '\n';
        return 1;
    }
    app.run();
}
```

## Migrating an existing event loop

1. Keep the model alive until the application has released its widgets. Construct `Application` after the model. Pass an existing `EventLoop&` to borrow a loop that outlives the application.
2. Move a single widget root into `createWindow`. Call `setFont` before creating windows to supply a bundled face. Otherwise Nuski loads a system font and shares text resources across windows.
3. Set `config.visible = false` when setup requires a live context. Resolve `app.session(handle)`, connect the hooks and call `show()`. A session is borrowed. Capture the handle in delayed work and resolve it again. Closed or recycled handles return null.
4. Use `app.run()` for automatic exit after the final top-level window closes. If the host already runs the loop, let it continue to drive the application. Keep the application alive until callbacks have returned.

The session owns the event, platform, close and accessibility callback slots. Access `context()` for widget focus, shortcuts, popups and optional integrations. The context's window and presenter pointers are borrowed. Do not replace their handlers. Use `onClosing` to disconnect tools before the presenter and widget tree go away.

A close request calls `onCloseRequested` synchronously. For asynchronous confirmation, return false, drain queued text events on the event loop, show one dialog when committed changes or pending durability syncs exist, and call `app.close(handle)` again once confirmed. The [settings example](../examples/settings/main.cpp) demonstrates a two-window workspace (`"document"` and independent `"settings"`) with durable settings (`settings.json`), clamped window geometry (`window-state.json`), plain UTF-8 document persistence, unified single-effective-`ActionRegistry` chrome (`MenuBar`, dense `ToolBar`, `CommandPalette`, shortcuts, and semantic actions), `LineEdit::canUndo()` / `LineEdit::canRedo()` history tracking, non-focus-stealing veto during active IME composition, independent window close/reopen survival in both orders, and coordinated multi-window Quit. Ctrl+F focuses the search field and Ctrl+P opens the preview in Settings. Use Command on macOS.

## Rendering and testing

Both `window::WindowConfig{}` and `app::defaultWindowConfig()` select `RendererPolicy::GpuFirst`. For native windows, the hybrid presenter tries GPU initialization immediately and falls back to software if needed. Set `config.renderer` to `RendererPolicy::Software` for software only. Explicit `RendererPolicy::HybridAuto` starts in software and attempts GPU initialization only when you call `HybridPresenter::upgradeToGpu()`.

System title bars remain enabled by default. The session never draws a second title bar.

Use `requestFrame()` to invalidate the window. Paint runs when exposed and requests coalesce. `onFrame` reports the actual presentation result and render and presentation durations. Inspect `FrameReport::result.usedGpu` when diagnosing a fallback. `renderUs` and `presentUs` are host-side durations. A successful presenter call can skip work while a window is hidden. Submission and display completion can occur at different times. The [desktop probe](benchmarks.md#desktop-cadence) also checks for an actual GPU submission.

On macOS, `WindowConfig::lowLatencyMetal` defaults to `true` for Nuski-owned Metal windows. It limits the layer to two drawables. Managed sessions also track time spent acquiring each drawable in `FrameReport::result.drawableWaitNs` (zero when unavailable). If `onFrame` keeps calling `session.requestFrame()`, Nuski can schedule the next redraw with a one-shot event-loop timer. It credits time spent in the callback and leaves the loop free for input. An independent redraw can run sooner. Hiding, resizing or closing cancels the pending timer. The animation tick policy stays separate.

Set `config.lowLatencyMetal = false` before creating the window to keep the layer’s default buffering and turn off adaptive redraw scheduling. Both settings use the optimized Metal renderer. External presentation keeps its own policy. See the [Metal comparison](benchmarks.md#metal-on-macos) for timing definitions.

On macOS, a newly exposed Cocoa window requests a redraw even when its initial paint arrived while occluded.

On Windows, the D3D12 presenter uses three flip buffers and two fence-protected command slots. The spare buffer lets the compositor retain a frame while rendering continues. Where available, a [DXGI waitable swap chain](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_3/nf-dxgi1_3-idxgiswapchain2-getframelatencywaitableobject) limits the queue to at most two frames. Nuski requests interval zero with tearing disabled. Newer work can replace an older queued frame.

For managed windows, the Win32 event loop can process messages, posts and timers while a frame is waiting for a DXGI slot or its command allocator’s fence. It checks readiness before the animation tick, layout and drawing. Multiple invalidations can share the pending paint. A hidden or closed window cancels the pending wait. A resize checks the last submission before replacing buffers. An occluded surface retries after 16 ms without sleeping in the paint callback.

Time spent waiting before a managed paint is outside `FrameReport::renderUs` and `presentUs`. Use intervals between `onFrame` callbacks to include scheduling delays. [GPU trace](benchmarks.md#windows-gpu-trace) shows the elapsed wait beside GPU and presentation timings. Direct calls to `Presenter::present()` remain synchronous. Driver calls including `Present`, buffer replacement and final teardown can still take time on the window thread.

<a id="choosing-a-windows-gpu"></a>

**Choosing a Windows GPU.** On systems with [DXGI GPU preference support](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_6/ne-dxgi1_6-dxgi_gpu_preference), Nuski tries minimum-power hardware first. Set `NUSKI_D3D12_GPU=high-performance` before launching an application to try a faster adapter first. Set it to `minimum-power` or remove it to restore the default. The presenter skips software adapters and devices without D3D12 support. Older systems use the available DXGI enumeration order. Both settings can choose the same GPU.

A discrete GPU can consume more power and can add presentation costs when the integrated GPU drives the panel. Compare both on your workload. The [Windows benchmark](benchmarks.md#windows-d3d12-vs-qt-quick) reports which device actually ran. Check the [sustained test](benchmarks.md#sustained-windows-runs) as well. On the reference laptop, Iris Xe had a higher P99 and a much lower worst interval than the RTX 3060.

**GPU atlas storage.** Metal, Direct3D 12 and both Vulkan renderers store glyph and sprite atlas pages as individual layers of a 2D texture array. Nine 2,048-pixel pages previously required an 18,432-pixel-tall texture, exceeding the 16,384-pixel limit on the test M4. Each layer now fits within one page. Page count still affects total memory. Direct3D 12 reuses up to 64 KiB per in-flight command slot for small edits after the corresponding fence completes.

Native windows follow system theme changes unless `context().followSystemTheme` is false.

For deterministic tests, borrow a `HeadlessEventLoop`, supply a fixed font and pass the same widget factory to `Application::createHeadless`. It forces software rendering even when you request `GpuFirst` and skips the platform accessibility bridge. Semantic snapshots remain available. Use the starter's `--headless-audit` as a working example.

## Input and system frames

The window session binds native text input to the current editor. Use the editor's committed change signal for validation and dirty tracking. The [text input guide](text-input.md) explains preview handling, protected fields and custom editors.

Leave `WindowConfig::decorated` enabled for a normal desktop window. On Linux, a decorated window requests compositor decorations on Wayland and can use a managed X11 window when the compositor declines and X11 is available. Inspect `Window::decorationMode()` before adding client chrome. A frameless window is an explicit application choice.

When saving and restoring window bounds across restarts, query `Window::normalLogicalSize()` and `Window::presentationState()` rather than raw maximized, fullscreen, tiled, or minimized dimensions. Clamp restored sizes against `Window::availableWorkArea()` and surface limits before showing the window.

## Clipboard and drag data

Check `Window::transferCapabilities()` on the event loop thread. The support flags describe the backend. The readiness flags describe the current press, focus or clipboard state. Always handle failure of the actual operation.

| Backend | Multi-format clipboard | Outbound data | Conditions |
| --- | --- | --- | --- |
| Wayland | Yes | Immediate and deferred | Clipboard ownership requires a valid serial. Drag needs an active press and a compatible data device. |
| X11 | Yes | Immediate and deferred | Selection ownership and an active press for drag |
| Windows | Yes | Immediate | OLE on the window thread. File drops remain available through the shell fallback if registration fails. |
| macOS | Yes | Immediate | A native press starts the AppKit session. |
| Headless | Per window | Simulated immediate | In-process loopback only. Requests with local pointer handling stay within the widget tree. |

For cross-platform transfers provide UTF-8 `text/plain`, explicit `text/html`, `image/png`, or a `text/uri-list` of absolute local paths. The private `application/x-nuski-richtext+json` format should accompany a plain text fallback. Windows accepts local drive paths. Network shares and promised files are outside this interface. Use `encodeUriList` for escaping. The native list adapters limit file lists to 4 MiB and 4,096 paths. A complete MIME payload allows 64 formats and 16 MiB.

Pass preferred MIME names to `clipboardData` in order. Validate writes before publishing. An ownership token only permits clearing while the window still owns that exact clipboard generation. A competing application can replace it at any time.

`DragPayload::payload` stays local. Set `externalAllowedActions` and populate `externalImmediate` with the public representations. Only provide deferred formats on backends that advertise support. An unsupported external request can leave the in-app drag active. `DropPerformed` is intermediate. Each initiated native request ends once with `Finished` or `Cancelled`. A terminal notification alone does not identify which action the target selected.
