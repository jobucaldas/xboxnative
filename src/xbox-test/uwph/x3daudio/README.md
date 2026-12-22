# X3DAudio 1.7

`core.h` implements the `x3daudio1_7.dll` math with no OS calls. `route.h` serves
it to x64 guests, and `app/host/x86/x86_x3daudio.h` marshals PE32 guests onto it.

| Export | Behavior |
|---|---|
| `X3DAudioInitialize` | Accepts the ten standard speaker masks and a positive speed of sound. Anything else returns `E_INVALIDARG` and zeroes the handle |
| `X3DAudioCalculate` | Matrix, LPF direct and reverb, reverb level, Doppler, emitter angle and distance, with cones, curves and inner radius |

`X3DAudioCalculate` writes nothing when it can't evaluate its arguments: an
uninitialized handle, a channel count that doesn't match, a curve with fewer than
two points, or a non-finite distance.

## Limits

- `X3DAUDIO_CALCULATE_DELAY` leaves `pDelayTimes` untouched
- `InnerRadiusAngle` doesn't change the matrix, as in Wine

## Differences from Wine

| Case | Here | Wine |
|---|---|---|
| Listener cone | Follows the angle from the listener to the emitter | Always uses the inner values |
| Cone `LPF` and `Reverb` values | Scale the LPF and reverb outputs | Ignored |
| LFE source channel on a layout without LFE | Dropped | Page fault |

## Test

```sh
bash src/xbox-test/uwph/x3daudio/test.sh
```

Runs the contract checks, then compares random geometry against Wine's
`x3daudio1_7.dll`. It needs `x86_64-w64-mingw32-g++` and `wine`.
