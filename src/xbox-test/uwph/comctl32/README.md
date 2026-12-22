# comctl32 window subclassing for guest windows

Guest HWNDs are user32 records, so the host `comctl32` must never see them.
`route.h` implements the subclassing API itself and the resolver injects the
record backend's `IsWindow`, `GetWindowLongPtrW`, `SetWindowLongPtrW` and
`CallWindowProcW` (as for `dwmapi` and `imm32`). Without them the calls fail with
`ERROR_NOT_SUPPORTED`.

| Export | Ordinal |
| --- | --- |
| `InitCommonControls` | 17 |
| `SetWindowSubclass` | 410 |
| `GetWindowSubclass` | 411 |
| `RemoveWindowSubclass` | 412 |
| `DefSubclassProc` | 413 |
| `InitCommonControlsEx` | by name only |

A window gets one chain. The first `SetWindowSubclass` saves the window's
procedure and installs a single dispatcher; later calls only add entries. The
dispatcher runs the newest entry first and each entry continues with
`DefSubclassProc`, down to the saved procedure.

- Adding an entry with the same procedure and id changes its `dwRefData` in
  place and keeps its position. The same procedure with another id is a separate
  entry.
- `GetWindowSubclass` returns the reference data (the pointer may be null).
- Removing an entry from inside a running message is safe, including its own:
  the message still reaches the entries below it, a removed entry that has not
  run yet is skipped, and the saved procedure is put back once the last
  dispatch of the window ends (never mid-message, and not if someone subclassed
  over us in the meantime).
- An entry added while a message runs sees the next message, not this one.
- `DefSubclassProc` is re-entrant: a nested message to the same window gets its
  own position in the chain. Called outside a dispatched message it returns 0.
- `WM_NCDESTROY` runs through the chain as any message, then the chain is dropped.
  A handle value reused by a later window starts clean.
- A null or invalid window, or a null procedure, fails with `FALSE`
  (`ERROR_INVALID_WINDOW_HANDLE` or `ERROR_INVALID_PARAMETER`). A window whose
  procedure cannot be read or replaced is not subclassed and leaves no chain.

No lock is held while calling the record backend or a subclass procedure: the
backend runs window procedures under its own lock, so holding ours there could
deadlock. As on Windows, the calls are meant for the window's own thread; other
threads may dispatch to a window concurrently.

`InitCommonControls` is a no-op (the classes need no registration here).
`InitCommonControlsEx` returns `TRUE` for a non-null argument whose `dwSize` is
`sizeof(INITCOMMONCONTROLSEX)`, else `FALSE` with `ERROR_INVALID_PARAMETER`.

`<commctrl.h>` is a desktop header, so `route.h` declares `SUBCLASSPROC` and the
`INITCOMMONCONTROLSEX` layout itself and `test.cpp` checks them against the SDK.

Run `bash src/xbox-test/uwph/comctl32/test.sh` (mingw-w64 and Wine). It drives the
route with a fake record backend (order, refdata, re-entrancy, removal during
dispatch, `WM_NCDESTROY`, invalid handles, threads) and replays one script on
message-only windows through Wine's `comctl32` and through this route with
Wine's user32 behind it, requiring identical traces. Wine accepts a destroyed
window in `SetWindowSubclass`; the route refuses it, as Windows does. This is
Wine evidence on the development machine, not Windows or Xbox execution proof.
