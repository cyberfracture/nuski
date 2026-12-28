# Desktop state and background work

A settings dialog, a document window and a toolbar can share one data model and command set. All the examples use the event loop thread for UI state. Include the headers shown in each example and link `Nuski::ui`.

## Show an external image through a dock panel

When your application already renders a video or canvas, you can composite Nuski on top of it. Link `Nuski::dock` and opt in at both layers. `UiContext::setTransparentRoot()` skips the implicit window fill. `DockWorkspace::setPanelTransparent(id)` skips the dock background in the content area whenever that panel is visible. The rest of the workspace keeps its theme.

```cpp
#include <nuski/dock/dock_workspace.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/layout.h>

struct Preview {
    nuski::ui::OverlayStack root;
    nuski::dock::DockWorkspace& dock = root.emplace<nuski::dock::DockWorkspace>();

    bool configure(nuski::ui::UiContext& ctx) {
        if (!dock.addPanel("preview", "Preview", std::make_unique<nuski::ui::Widget>()))
            return false;
        ctx.setTransparentRoot();
        return dock.setPanelTransparent("preview");
    }

    nuski::gfx::RectF imageArea(const nuski::ui::UiContext& ctx) const {
        auto* widget = dock.panelWidget("preview");
        if (!widget || !widget->visible) return {};
        return ctx.physical(widget->clippedBounds);
    }
};
```

Use a panel widget that leaves the image area unpainted. It can still draw controls, take focus and handle input. The tab strip, borders, splitter handles and modal overlays paint normally. Avoid an opaque fill on an ancestor of the dock.

Call `preview.configure(ctx)` once. After each `ctx.RenderFrame(preview.root, list, width, height, scale)`, use `preview.imageArea(ctx)` for the content rectangle in physical pixels. It excludes the tab strip and follows layout changes. Skip the external image when the rectangle is empty.

For a software overlay, resize a `nuski::gfx::SoftwareBackend` to the physical target size using `nuski::gfx::FramebufferFormat::RGBA8`. Clear to transparent with `sw.renderIncremental(list, ctx.glyphs.atlas, ctx.sprites.atlas, {0, 0, 0, 0})`. Composite the premultiplied sRGB pixels over the image. The root option controls the draw list only. It does not configure a transparent desktop window.

Register or add the panel before setting transparency. An unknown ID returns `false`. The setting stays with the registered panel across moves and layout restores. Layout JSON stores placement, so set transparency again when registering the panel at startup. Both options default to opaque backgrounds. Pass `false` to either setter to restore its default.

## Share selection across views

Use an `ItemModel` for an ordered collection of rows with unique, nonempty keys. Keep one `ItemBinding` alive per view, for as long as the view uses the model. The binding owns a shared reference to the model and a weak reference to its view.

```cpp
#include <nuski/ui/item_model.h>

struct Settings {
    std::shared_ptr<nuski::ui::ItemModel> model = std::make_shared<nuski::ui::ItemModel>();
    nuski::ui::ItemBinding table, tree, list;

    Settings(nuski::ui::TableView& t, nuski::ui::TreeView& r, nuski::ui::VirtualList& l)
        : table(model, t), tree(model, r), list(model, l) {
        t.setColumns({{"name", "Setting"}, {"value", "Value"}});
        model->insert({"display", {"Display"}});
        model->insert({"scale", {"Scale", "125%"}, "display"});
        model->selection().selectOnly("scale");
    }
};
```

- Insert a parent before its children. Removing a parent removes its subtree. A move uses the final zero-based position in the source order and leaves parentage unchanged.
- `find` and `indexOf` use the source key index. For a sorted table, `binding.keys()[i]` maps a displayed row to its source key. A tree uses `visibleRows()[i].id` after expansion or collapse.
- The first two cells supply the title and detail for lists and trees. Tables read cells through their provider. An ordinary cell edit updates a list item or invalidates one table row. Structural edits can rebuild a projection, including the visible tree.
- `setSort` accepts a strict ordering of two rows. `setFilter` accepts a row predicate. An empty function restores natural order or removes a filter. Keep these functions free of side effects. A filter retains the ancestors of matches and preserves selection on hidden keys.
- A table can keep multiple selected keys (using compact span representation for large range selections and tracking updates via `KeyedSelectionModel::revision()`). The single-selection views follow the focus key. Selecting in a single-selection view replaces the shared selection. When a model changes, each binding keeps the previous visible top row (or nearest surviving neighbor) anchored at the same vertical offset and updates `TableView` via `rowsUpdated` or `VirtualList` in place via `spliceItems`/`moveItem`/`updateRange` without breaking active scrollbar or reorder drags.

For delayed content, insert stable placeholder keys, then pass a source range to `ItemModel::load` (optionally supplying a `supersedeKey` to coordinate independent page requests). The loader receives a stop token and a copy of the requested keys, and returns one cell vector per key in that order. A successful page publishes one `Page` change covering the affected source range and merges incrementally into sorted or filtered bindings. A later request, direct edit, or removal and reinsertion of the same key takes precedence. Moving a row while loading preserves the association. This model stores every key in memory. For servers with an unknown or very large key space, the direct `TableView::setVirtualModel` API remains available.

## Tie work to a widget or window

```cpp
#include <nuski/core/task_scope.h>
#include <nuski/ui/controls.h>

nuski::TaskHandle refresh(nuski::ui::Label& status, nuski::ThreadPool& pool,
                          nuski::EventLoop& loop,
                          std::function<std::string(nuski::TaskStopToken)> read) {
    auto target = nuski::WeakRef<nuski::ui::Label>(status);
    auto display = [target](std::string text) {
        target.invoke([&](auto& label) {
            label.accessibleName = std::move(text);
            label.requestFrame();
        });
    };
    return status.tasks().run(pool, loop, "refresh",
        [read = std::move(read)](nuski::TaskStopToken stop, auto report) {
            report(0.0);
            return read(stop);
        },
        display,
        [display](std::exception_ptr) { display("Could not refresh"); },
        [display](double) { display("Refreshing…"); });
}
```

Keep the pool and event loop alive for the operation. Create, use and destroy the scope on the UI thread. The worker owns its inputs and checks `stop.stop_requested()` during expensive work. `nuski::TaskStopToken` aliases `std::stop_token` where available and supports the same polling check on older standard libraries. Dropping the handle leaves the job running. Use `cancel()` for one operation or `cancelAll()` for a scope. A nonempty key supersedes the previous job in that scope. An empty key allows independent work.

Cancellation is cooperative. It suppresses pending progress, success and error callbacks even when already queued. Widget destruction, accepted window close and owner destruction cancel their work. A vetoed close leaves tasks running. Progress callbacks are posted individually, so report meaningful milestones. Queue admission errors are synchronous. The `posted` future indicates whether a terminal callback reached the loop queue. Avoid blocking on it in an event handler.

## Use one command across controls

```cpp
#include <nuski/ui/app_chrome.h>

void setupCommands(nuski::ui::ActionRegistry& registry, nuski::ui::UndoStack& history,
                   nuski::ui::UiContext& ctx, nuski::ui::Widget& panel,
                   nuski::ui::Button& undo, nuski::ui::PopupMenu& menu) {
    history.bind(registry);
    registry.bindShortcuts(ctx, panel);
    registry.bind(undo, "edit.undo");
    registry.populate(menu, {"edit.undo", "edit.redo"});
    registry.setShortcut("edit.undo", nuski::window::Key::Z,
                         nuski::window::ModCtrl, "Ctrl+Z");
}
```

Keep the history and registry alive with the document. `UndoStack::push(apply, revert)` executes the edit and records both operations. An edit after undo drops the redo branch. The stack defaults to 100 edits. Exceptions from an operation leave the history cursor unchanged. Capture the state needed to reverse the edit and use weak references for UI targets.

Register ordinary commands with `registerAction`. Reuse their IDs with `MenuBar`, `ToolBar`, `CommandPalette`, buttons and context menus. Use registry setters to notify live controls. Populate a fresh menu once. An empty ID adds a separator. An accessible click on a bound button follows the same trigger path as a pointer click.

Focused controls get the first chance to handle a key. Then the nearest bound ancestor wins. A disabled local command shadows the same shortcut on its parent. The current modal scope limits traversal. The one-argument `bindShortcuts(ctx)` installs window-wide defaults. `shortcutConflict` returns the ID of another action using the combination in that registry. `setShortcut` rejects conflicts and unknown IDs. Use `Key::Unknown` to clear a shortcut and supply the platform-appropriate hint when rebinding.

## Navigate a document

Link `Nuski::richtext`. Keep stable section names in your document model and resolve each name to a top-level index in `RichDocument::blocks` when loading a new revision.

```cpp
#include <nuski/richtext/document_view.h>

bool showSection(nuski::richtext::DocumentView& view, std::size_t index) {
    return view.scrollToBlock(index);
}
```

`scrollToBlock` accepts a zero-based index even before the first paint. An invalid index leaves the view unchanged and returns false. A table or a container counts as one block regardless of its descendants. `DocPos` instead counts individual text blocks in depth-first order.

The selected block stays aligned to the viewport top across resize, zoom and `updateDocument` while enough content remains below it. Scrolling, navigating to a find result or calling `setDocument` ends the alignment. After layout, `view.layout().blockBounds()` gives the top-level border boxes in source order.

For an exact return on the same layout, save `view.scrollOffset()` before leaving. Call `view.setScrollOffset(saved)` after restoring the document. These coordinates use unzoomed layout units. The view clamps both axes once geometry is available. Neither navigation method moves the selection.

With the view focused, the arrow keys scroll on either axis, Page Up and Page Down retain a little overlap, and Home and End jump to the beginning and end. At a scroll boundary the key can bubble up to an enclosing view.

See [Testing Nuski](testing.md) for the automated checks and replay commands.
