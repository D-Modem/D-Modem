# Floating point numbers

The code names its floating point types `f32` and `f64`. The names are
in `include/dm_types.h`, together with the integer names (`u8`, `s16`
and the others).

| Name | Format | Standard C type |
|---|---|---|
| `f32` | IEEE 754 binary32 (24 bit significand) | `float` |
| `f64` | IEEE 754 binary64 (53 bit significand) | `double` |

## What the names guarantee

`dm_types.h` examines the format of the two types when it compiles
(`FLT_MANT_DIG`, `DBL_MANT_DIG`, the exponent ranges and the sizes). If
a system has a different format, the build stops with an error. Thus no
build can calculate in a different format and hide it.

The format is the same on all the systems that we build for, with
Clang, GCC and the compiler of Microsoft.

## What the names do not guarantee

The format of a number in memory is not sufficient to make all results
bit-exact on all systems. Three other causes can change the last bits of
a result. The table shows each cause and what the project does about it.

| Cause | Effect | What the project does |
|---|---|---|
| Fused multiply-add (FMA) | The compiler can calculate `a * b + c` with one rounding operation on a CPU that has FMA (arm64, new x86-64). | All builds use `-ffp-contract=off` (top-level `CMakeLists.txt`). |
| The mathematics library | `sin()`, `log()`, `sqrt()` and the `float` functions (`sinf()`) can round differently in each C library. | `dsp_sinf()`, `dsp_cosf()` and `dsp_atan2()` in `dsp/dsp.h` give the same result with all libraries. The pumps use them where a result must be the same on all systems. |
| NEON on 32-bit ARM | The NEON unit of an ARMv7 CPU changes very small `f32` values (denormals) to zero. The VFP unit and all other vector units keep them. | Only the `vec4` loops use NEON ([simd-details.md](simd-details.md)). The pumps do not keep denormals in these sums: the `base` and `neon` sets give the same `dmodem_bench` fingerprints. |
| x87 arithmetic | A 32-bit x86 build without SSE2 calculates in the 80 bit registers of the x87 unit. A result can have more precision than its type before the CPU stores it. | See [x87 builds](#x87-builds). |

## x87 builds

Two builds use x87 arithmetic: the build for Windows 98 (`win98`, i486)
and the build for Windows 95 (`win32-picolibc`). These CPUs do not have
SSE2, thus the builds cannot use a different unit. In these builds
`FLT_EVAL_METHOD` is 2.

The modem operates correctly in these builds. But the last bits of a
measurement (for example, a level in dB) can be different from the same
measurement in a 64-bit build. CI compiles these two builds and does not
run the transcript tests on them.

All other builds calculate each operation in the type of its operands
(`FLT_EVAL_METHOD` is 0). The 32-bit test programs that link the
libraries of the original drivers use `-msse2 -mfpmath=sse` for the code
of our modem (`DMODEM_M32_FP` in `dsp/test/CMakeLists.txt`). Thus their
results are the same as those of the 64-bit programs.

## Where the results must be the same

- `CoreEquiv.SameTranscript` compares the transcript of each script call
  with a recorded transcript (`core/test/scripts/*.expect`). The
  comparison is exact on Linux, macOS and Haiku.
- On Windows, the comparison permits small differences in the
  measurements (`close_enough()` in `core/test/core_equiv.cpp`), because
  the mathematics library of Windows rounds differently.
- `dmodem_bench` calculates a fingerprint of each case
  ([benchmark.md](benchmark.md)). Compare fingerprints only between
  builds for the same system.

## Rules for new code

1. Use `f32` and `f64`. Do not use `float` and `double`. The test
   `float_check` (`cmake/float_check.py`) finds them.
2. Include `dm_types.h` in each file that uses the names.
3. Do not use `long double`. Its format is different on each system.
4. In a pump, if a result has an effect on a decision or on a
   transcript, use `dsp_sinf()`, `dsp_cosf()` and `dsp_atan2()`. Do not
   use `sinf()`, `cosf()` and `atan2f()` there.
5. Do not add `-ffast-math` or other options that change the arithmetic.
6. For a loop with vector instructions, use the types of `dsp/simd.h`
   and obey the rules in [simd-details.md](simd-details.md).

To run the test alone:

```sh
ctest --test-dir build -R float_check
python3 cmake/float_check.py . [FILE...]
```

## Files that keep the standard names

These files use `float` and `double`. `float_check` ignores them.

| File or folder | Reason |
|---|---|
| `frontend/dmodemd/dmodem.h` | The public header of libdmodem. A program that includes it must not get our short names. |
| `frontend/asterisk/`, `frontend/freeswitch/`, `frontend/pbx/` | Modules that we build in the source tree of a different project. They do not include `dm_types.h`. |
