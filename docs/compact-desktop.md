# Compact desktop controls

Enable the style on a window's UI context before rendering its first frame.

```cpp
ctx.setCompactDesktop(true);
```

The flag is independent of the palette. It can also be changed while the window
is open. Passing `false` restores the standard controls. Other windows keep
their own settings.

* Push buttons, menu buttons, checkboxes, combo boxes and single-line fields
  use a 25 logical pixel height unless explicitly sized. A combo box has a
  separate arrow area. Open menus, highlighted items, focus outlines, dialog
  clips and shadows follow the same square edges as the controls.
* Overflowing multiline fields and popup menus have visible tracks. Drag the
  thumb, click the track, use the wheel, or navigate with the keyboard.
  `LineEdit::contentHeight(ctx)` measures wrapped lines at the arranged width,
  including field padding, for editors that grow to fit.
* Custom widgets can call `ctx.controlRadius(normalRadius)` and
  `ctx.drawChevron(painter, slot, ink, UiContext::Chevron::Down)`. The latter
  centers a cached vector mask in a logical rectangle. Up and Right are also
  available. The style leaves application drawing primitives and circular
  indicators such as radio buttons alone.

Run `ctest --preset sanitize -R test_compact_desktop` after building the tests.
