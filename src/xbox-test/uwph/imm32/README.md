# IMM32 without an IME backend

This module implements eight imports used by Megabonk for the current backend,
which creates no input contexts. It does not implement IME text entry.

`ImmGetContext` returns no context. A null HWND sets
`ERROR_INVALID_WINDOW_HANDLE`; validated guest windows have no associated
context. An invalid guest window sets `ERROR_INVALID_WINDOW_HANDLE`; an absent
record validator sets `ERROR_NOT_SUPPORTED`. `ImmGetCompositionStringW` returns zero without touching the buffer.
`ImmGetConversionStatus` and `ImmSetCompositionStringW` fail without modifying
output arguments. `ImmNotifyIME` fails and clears last error for a null HIMC.
Composition, conversion, set-composition, and notification calls reject every
non-null foreign HIMC with `ERROR_INVALID_HANDLE`, preserving output buffers.
`ImmReleaseContext` returns TRUE because there is no reference to release,
matching Wine's implementation rather than claiming an IME operation occurred.

These functions follow the no-context branches of Wine 10's
`dlls/imm32/imm.c`, with ABI signatures checked against `imm32.spec` and the
Windows headers. Guest HWND/HIMC values are never passed to the host IMM32.
`ImmAssociateContext` and `ImmAssociateContextEx` support detaching an absent
context from a validated guest window. The resolver receives the record
backend's `IsWindow` export; no native HWND validator sees guest pointers.
Non-null foreign contexts fail with `ERROR_INVALID_HANDLE`. `IACE_DEFAULT`
fails with `ERROR_NOT_SUPPORTED` because this backend cannot create its default
IME. Unknown flag combinations fail and preserve last error, following Wine.
A missing window validator fails with `ERROR_NOT_SUPPORTED`; invalid windows
fail with `ERROR_INVALID_WINDOW_HANDLE`. Null `ImmAssociateContextEx` returns
FALSE preserving last error, matching Wine's immediate return. Child detach
succeeds because every guest child also has no context.

`ImmCreateContext` resolves but always fails with `ERROR_NOT_SUPPORTED` and
returns no HIMC, so a title that probes for IME support gets an honest "no IME"
answer instead of a missing import. This closes the imm32 gaps listed for the
x64 owned games Cyberpunk 2077, Death Stranding Director's Cut and Destroy All
Humans!. Wine would create a context; this backend
deliberately does not. A future input-context backend must replace these routes
together; it cannot keep these functions while enabling context creation
elsewhere.

The no-IME exports follow the same rule. `ImmDestroyContext` fails with
`ERROR_INVALID_HANDLE` for null and foreign handles, as Wine does, since no
HIMC is ever issued. `ImmGetDescriptionA/W` and `ImmGetIMEFileNameA/W` return
zero and leave the buffer and last error alone. `ImmGetProperty` returns zero
for every index: no layout here is an IME. Wine reports its built-in IME's
values instead, so this is a deliberate difference, like `ImmIsIME`.
`ImmGetDefaultIMEWnd`, `ImmGetOpenStatus`, `ImmSetOpenStatus` and `ImmIsIME`
keep their no-IME results. `ImmSetCompositionWindow` and `ImmSetCandidateWindow`
fail with `ERROR_INVALID_HANDLE` for a null HIMC as well as a foreign one,
matching Wine. `ImmGetContext` and `ImmReleaseContext` already cover the window
context calls these titles make.

The lock family follows the same split. `ImmLockIMC` has no context to return
(NULL) and `ImmUnlockIMC` has nothing to unlock (FALSE), which is Wine's
`get_imc_data(NULL)` path; a foreign HIMC is rejected with
`ERROR_INVALID_HANDLE` like every other context call here. `ImmLockIMCC` and
`ImmUnlockIMCC` are the real implementation: Wine's imm.c forwards them
straight to `GlobalLock`/`GlobalUnlock` with no context lookup, so an IMCC block
this process allocated locks and unlocks exactly as it does under Wine,
including the `ERROR_NOT_LOCKED` on a second unlock. `ImmDisableTextFrameService`
returns FALSE without touching the last error, matching Wine's unimplemented
stub.

Run `bash src/xbox-test/uwph/imm32/test.sh` for off-device tests. The test compares
return values, last error, and output preservation with Wine's IMM32 exports
for null and foreign contexts through typed WINAPI function pointers. This is Wine
evidence on the development machine, not Windows or Xbox execution proof.
The routing-plan CSV count is unchanged by adding individual resolver routes.

Association tests add null-HWND Wine differentials and a guest-record validator
regression for detach, children, unsupported defaults, invalid handles and flags.
Lock tests add the null/foreign context differentials plus a real movable global
block (each side gets its own, since the lock count is per block).
The no-IME tests compare destroy, the two window setters, and the description
and file name calls against Wine (Wine 11.23 locally) for null and foreign
handles and null and English layouts. On Wine 9.0/10.0/11.0 before window
creation (`default_imc == 0`), `ImmDestroyContext(nullptr)` returns `FALSE`
early without changing last error, so the test compares only the return value
for null and asserts `ERROR_INVALID_HANDLE` against this backend's contract,
while comparing both return value and last error for a foreign non-null handle.
Creation and `ImmGetProperty` are asserted against this backend's own contract
because Wine's built-in IME differs.
