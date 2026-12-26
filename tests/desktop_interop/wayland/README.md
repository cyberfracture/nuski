# Native Wayland qualification

From the source root, enable the optional Linux desktop tests and build
the Wayland client against `Nuski::ui`.

```sh
cmake --preset debug -B build/desktop -DNUSKI_DESKTOP_INTEROP=ON
cmake --build build/desktop --target nuski_interop_kwin
ctest --test-dir build/desktop -R '^kwin_(scale|ime)$' --output-on-failure
```

To choose a log directory, run the same checks directly.

```sh
python3 tests/desktop_interop/wayland/run_kwin.py build/desktop/nuski_interop_kwin --output build/wayland-lab
python3 tests/desktop_interop/wayland/run_kwin.py build/desktop/nuski_interop_kwin --output build/wayland-lab --ime
```

The runner uses Python's standard library and the system installations of
`kwin_wayland`, `kscreen-doctor`, `setpriv`, `dbus-daemon` and `gdbus`. KWin
needs a software render node at `/dev/udmabuf` and Mesa software rendering.
The second run also needs `ibus-daemon`, `ibus-wayland` and the IBus simple
engine. Missing tools or an inaccessible render node yield exit code 77.
Each scenario must exit 0 to pass. The lab was exercised with KWin 6.8.4
and IBus 1.5.35-rc1.

Each invocation starts a fresh virtual KWin compositor with its own temporary
home, socket and session bus. The bus has no service activation directories.
No host display, session bus or input method address is inherited. The lab
keeps `kwin.log` and the client's `WAYLAND_DEBUG` trace in `probe.log`.
The composition run uses the prefix `ime-`. These traces contain the test
editor's synthetic text.

## Display transitions

The probe maps a 321 × 181 Nuski editor on a native Wayland surface. Both
the client and the XDG decoration exchange must confirm a system title bar.
KWin moves the mapped window between two virtual outputs. KScreen sets the
second output to 150%, then changes it to 125% while the window is there.
The window returns to the first output at 100%.

The check compares each resize event, native surface and submitted software
buffer against KWin's configured logical size and fractional scale. KWin
can adjust the logical size when the decorated frame moves. For example,
a 321 × 181 client at 150% needs a 482 × 272 buffer. If KWin requests
321 × 182 on the return trip, that is the expected size at 100%.

## Input method

KWin starts a private `ibus-wayland` client. KWin's test keyboard sends
Ctrl+Shift+U to IBus, waits for the editor to show the preedit, then
enters `540d` and Return. The resulting `名` must reach Nuski through
Wayland text-input-v3. The test requires the reversed selection in
`New name` to survive the preview, one document change to `New 名` on
commit and a single undo restoring the original selection.
