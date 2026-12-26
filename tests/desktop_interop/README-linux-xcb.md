# Linux XCB desktop qualification

Run `python3 scripts/quality.py desktop` for all three private desktop tests.
To run just the XCB scenario, enable the fixtures and build the native client.

```sh
cmake --preset debug -B build/desktop -DNUSKI_DESKTOP_INTEROP=ON
cmake --build build/desktop --target nuski_interop_linux_xcb
ctest --test-dir build/desktop -R '^xcb_desktop$' --output-on-failure
```

The C++20 client links to `Nuski::window`. The Python runner uses only the
standard library. Put `Xvfb`, `xauth`, `dbus-daemon`, `openbox`, `xprop`,
`xdotool`, `xclip`, `kate` and `dolphin` on `PATH`. Missing commands cause
exit code 77. A successful qualification requires exit code 0.

The runner starts an authenticated Xvfb display, Openbox and a private
D-Bus session without service activation. The children get a temporary
home and runtime directory, with no inherited desktop session or system
bus. The harness removes the temporary files and stops its clients on exit.
It prints Nuski's event log and recent desktop diagnostics on failure.

## What the run checks

- The client reports an XCB surface and system decoration. Openbox supplies
  a measurable titlebar. Double-clicking it maximizes and restores the window
  as observed through Nuski's window state events.
- Kate selects and copies UTF-8 text. Nuski reads it on Ctrl+V, then
  publishes different text on Ctrl+C. Kate pastes and saves that text.
  The test reads the saved file, allowing Kate's final newline.
- Dolphin drags two files onto the right half of the client, which rejects
  the offer. Dragging onto the left half accepts Copy and delivers the
  exact decoded paths. The names include Unicode, spaces and URI punctuation.
- Nuski offers two other files to Dolphin. Escape cancels the first attempt.
  Holding Ctrl for the second drop selects Copy. Both destination files must
  match their source bytes. Closing the source with Alt+F4 during a third drag
  must cancel it. Each drag must report exactly one terminal outcome.

The driver sends real keyboard and pointer input through X11. It uses
`xclip` only to observe when Kate and Dolphin have populated the private
clipboard. The pointer positions assume Dolphin's fresh-profile icon view
with the Places sidebar, Qt Fusion style and a 96 DPI display. If a desktop
package changes that layout, check the initial item position in
`drag_from_dolphin`. The harness was exercised with Kate and Dolphin 26.12.0
and Openbox 3.6.1.
