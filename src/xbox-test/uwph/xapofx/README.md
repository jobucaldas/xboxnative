# XAPOFX 1.5

`route.h` serves `CreateFX` from `xapofx1_5.dll` to x64 guests. No XAPO effect is
available.

| Call | Result |
|---|---|
| Any class ID | `CLASS_E_CLASSNOTAVAILABLE`, `*ppApo` cleared |
| Null class ID | `E_INVALIDARG`, `*ppApo` cleared |
| Null `ppApo` | `E_INVALIDARG` |

## Test

```sh
bash src/xbox-test/uwph/xapofx/test.sh
```

It needs `x86_64-w64-mingw32-g++` and `wine`.
