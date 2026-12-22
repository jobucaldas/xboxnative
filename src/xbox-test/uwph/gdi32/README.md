# Launcher GDI object query

The isolated launcher route resolves Megabonk's `gdi32.dll!GetObjectA`.
This backend creates no guest GDI objects, so every object lookup fails with
zero, preserving the output buffer and last error. Wine 10's
`dlls/gdi32/objects.c` delegates unknown non-font handles to
`NtGdiExtGetObjectW` in `dlls/win32u/gdiobj.c`, which has this behavior;
`gdi32.spec` supplies the three-argument signature.

Guest numeric handles never reach host GDI. This does not supply bitmap,
font, pen, DC, OpenGL, or rendering support. A future guest GDI object
registry must replace this route and implement successful object queries.

Run `bash src/xbox-test/uwph/gdi32/test.sh` for off-device Wine comparisons
through resolved WINAPI pointers: invalid handles, negative/zero/positive
sizes, null/non-null output, buffer guards, last error and resolver isolation.
These tests do not establish Xbox execution or reduce a measured console
missing-import count. No console test has run for this route.

`GetDeviceCaps` resolves only when the caller supplies the packaged record
DLL's `uwph_u32c_device_caps` hook. The launcher supplies that hook from the
same DLL used by USER32. The hook accepts only live guest DC records from
`GetDC`; unknown or released records return zero and `ERROR_INVALID_HANDLE`,
matching Wine's `win32u/dc.c` and `gdiobj.c`. No guest handle reaches host GDI.

For live records, display dimensions follow `uwph_u32c_configure`, matching
`GetSystemMetrics` and `EnumDisplaySettings`. Color depth, refresh and DPI
describe the existing virtual display (32 bits, 60 Hz, 96 DPI), not measured
physical output. Physical millimeter dimensions use Wine's DPI conversion.
`device_caps.h` implements the documented capability indices; Wine 10's
`win32u/driver.c` provides the display/color relationships. Rendering capability
bits remain zero because there is no GDI drawing backend. This route does not
provide pixel formats, OpenGL, bitmaps, fonts or drawing.

After `bash src/xbox-test/uwph/user32/build.sh`, run
`bash src/xbox-test/uwph/gdi32/caps-test.sh`. It exercises the actual UWP DLL under
off-device Wine: 40 invalid-DC differential cases, live/released and independent
DCs, display reconfiguration, dimensions up to LONG_MAX, preserved last error,
conservative capability bits, and driver-independent Wine display values.
Launcher routing requires integration into the current runtime before real
Play acceptance; building this older probe launcher is not console proof.

`ExtEscape`, `GetGlyphIndicesW`, `GetGlyphOutlineA` and `GetGlyphOutlineW`
resolve and fail honestly: there is no printer or font driver, so no escape is
supported and no glyph data is produced or faked. A DC is a registry DC or an
unknown non-null handle (a user32 window DC this registry cannot classify); null
and non-DC registry objects are invalid. `ExtEscape` on an invalid DC returns
zero with `ERROR_INVALID_HANDLE`; on any DC every escape, `QUERYESCSUPPORT`
included, returns zero (unsupported) with last error and outputs untouched, as
on Wine. `GetGlyphIndicesW` returns `GDI_ERROR` for an invalid DC or negative
count, zero for a zero count, `ERROR_INVALID_PARAMETER` for null buffers (Wine
dereferences them), and otherwise `GDI_ERROR` with `ERROR_NOT_SUPPORTED`.
`GetGlyphOutlineA/W` return `GDI_ERROR` for an invalid DC, a null `MAT2` or an
unknown format (base format above 6 after removing `GGO_GLYPH_INDEX` and
`GGO_UNHINTED`), leaving last error alone; the A call alone sets
`ERROR_INVALID_HANDLE` for an invalid DC without `GGO_GLYPH_INDEX`, as Wine does.
A null `GLYPHMETRICS` is `ERROR_INVALID_PARAMETER` (Wine tolerates it), and a
valid call is `GDI_ERROR` with `ERROR_NOT_SUPPORTED`. No buffer is ever written.
The test compares Wine return values only; last error is this backend's contract
because Wine versions differ on it (observed on Wine 11.23). These routes close
the gdi32 gaps listed for the x64 owned games Cyberpunk 2077, Death Stranding
Director's Cut and Destroy All Humans!.

`ChoosePixelFormat` returns zero and preserves last error because this backend
has no OpenGL driver formats to select. Wine 10 `opengl32/wgl.c` returns zero
before scoring the requested descriptor when `wglDescribePixelFormat` reports
no formats; its `get_pixel_formats` failure path does not set last error.
The route never forwards guest DCs to host GDI. This is an explicit failure,
not a usable pixel format or OpenGL implementation. `test.sh` exercises 36
readable descriptor requests through the resolved WINAPI pointer, checking
unchanged descriptors and last error. These are null-driver contract tests;
the host Wine display driver may expose formats and is not their oracle.

`CreateDCA` widens its ANSI names (code page `CP_ACP`, `NULL` stays `NULL`) and
calls the `CreateDCW` route, so it accepts and refuses exactly the same display
DCs and sets the same `ERROR_INVALID_PARAMETER`. The port and `DEVMODE` are
ignored and never read.

`GetPixel` reads back the pixel `SetPixel`, `BitBlt` and the other drawing
routes wrote to the bitmap selected into a memory DC, on top-down and bottom-up
sections alike. A DC with no bitmap surface (a display DC, a window DC, a null,
deleted or non-DC handle) and any point outside the bitmap return `CLR_INVALID`
with last error untouched (matching the null-driver contract). A new memory DC holds the 1x1 stock
bitmap, so only point (0, 0) is inside it.

`SetStretchBltMode` keeps one mode per registry DC (memory or display), starting
at `BLACKONWHITE` (1) and returning the previous mode. Modes 1 to 4 are valid
(`BLACKONWHITE`, `WHITEONBLACK`, `COLORONCOLOR`, `HALFTONE`; the `STRETCH_*`
names share the values). As in Wine, a mode outside 1 to 4 is checked first
and returns zero with `ERROR_INVALID_PARAMETER` without touching the stored
mode; an unknown DC with a valid mode returns zero with last error untouched. `StretchBlt` still
copies by nearest neighbour whatever the mode.

The 29 WDDM thunks `D3DKMTCreateAllocation2`, `D3DKMTCreateContext`,
`D3DKMTCreateDevice`, `D3DKMTCreateSynchronizationObject`, `...Object2`,
`D3DKMTDestroyAllocation`, `D3DKMTDestroyContext`, `D3DKMTDestroyDevice`,
`D3DKMTDestroyKeyedMutex`, `D3DKMTDestroySynchronizationObject`, `D3DKMTEscape`,
`D3DKMTGetDeviceState`, `D3DKMTGetMultisampleMethodList`, `D3DKMTLock`,
`D3DKMTOpenResource`, `D3DKMTPresent`, `D3DKMTQueryAdapterInfo`,
`D3DKMTQueryAllocationResidency`, `D3DKMTQueryResourceInfo`, `D3DKMTRender`,
`D3DKMTSetAllocationPriority`, `D3DKMTSetContextSchedulingPriority`,
`D3DKMTSetDisplayPrivateDriverFormat`, `D3DKMTSetQueuedLimit`,
`D3DKMTSignalSynchronizationObject`, `...Object2`, `D3DKMTUnlock`,
`D3DKMTWaitForSynchronizationObject` and `...Object2` each take one pointer to
their `D3DKMT_*` block and return an `NTSTATUS`. There is no WDDM adapter,
device or kernel driver here, so no handle is created and nothing reaches the
host: a null block is `STATUS_INVALID_PARAMETER` (`0xC000000D`) and any other
pointer is `STATUS_NOT_SUPPORTED` (`0xC00000BB`). The block is never read or
written, and last error is left alone because these are `NTSTATUS` APIs. Other
`D3DKMT*` names stay unresolved.

`test.sh` checks `CreateDCA` against Wine for success or failure, `GetPixel` and
`SetStretchBltMode` against Wine return values over DIB sections and DCs, and
each thunk through its resolved pointer. Wine implements only some of the
`D3DKMT*` thunks and with its own statuses, so for those it is checked only for
the export and a failing status on a null block. Last error for the new routes
is this backend's contract. These routes address gdi32 gaps listed for
the x64 owned games Cyberpunk 2077 and Final Fantasy XIV; no console test has run.
