# Vector instructions (SIMD): technical details

This page gives the details of `dsp/simd.h`. For the overview, refer to
[simd.md](simd.md).

## The forms

| Form | Selected when | Types | `DMODEM_SIMD_FORM` |
|---|---|---|---|
| Vector extension | GCC or Clang (`__GNUC__`, `__clang__`) | `__attribute__((vector_size(16)))` of `f32` and of `f64` | `"vector"` |
| Intrinsics | Microsoft's compiler with `_M_X64`, or with `_M_IX86_FP` 2 or more (`/arch:SSE2`) | `struct { __m128 v; }` and `struct { __m128d v; }` | `"intrin"` |
| Arrays | All other compilers and targets | `varr<f32, 4>` and `varr<f64, 2>` (one template) | `"scalar"` |

Two macros select a form for a test:

| Macro | Effect |
|---|---|
| `DMODEM_SIMD_SCALAR` | The array form on all compilers. `DMODEM_VEC4_SCALAR`, the old name, has the same effect. |
| `DMODEM_SIMD_INTRIN` | The intrinsics form with GCC and Clang on x86. |

### Old CPUs

With GCC and Clang, the vector extension also compiles for a target that
has no vector unit. The compiler then does each element with the FPU. We
examined the code of Clang for these targets:

| Target | Instructions for a `vec4` loop |
|---|---|
| i486 (`win98`) | x87 FPU instructions |
| PowerPC 750 (G3) | FPU instructions (`fmuls`, `fadds`) |
| PowerPC 7450 (G4, `-mcpu=7450`) | AltiVec instructions (`vmaddfp` with a zero of -0.0, `vaddfp`) |

AltiVec has no multiply instruction for floats. The compiler uses
`vmaddfp` with an addend of -0.0, which gives the product with one
rounding. Thus the results are the same as the results of the FPU. This
is true only when the AltiVec unit uses its IEEE mode (the Java mode: the
NJ bit of the VSCR is 0). In the other mode, the unit changes very small
values (denormals) to zero.

A build for the G3 and the G4 together uses the FPU. A runtime selection
of AltiVec is not part of this change.

## Rules for code that uses the types

1. Keep one partial sum in each element. Write the loop so that each
   element gets its terms in the same order as the plain loop.
2. Add the elements at the end in a fixed order, for example
   `vec4_sum()`: `(v0 + v1) + (v2 + v3)`.
3. Do not use a fused multiply-add. The build compiles with
   `-ffp-contract=off` ([floating-point.md](floating-point.md)).
4. Do not change the number of partial sums of a loop. A different
   number changes the results and the `dmodem_bench` fingerprints.
5. Add a case to `dsp/test/simd_test.cpp` for each new operation in
   `simd.h`.

## The code that uses the types

| Code | File | Type |
|---|---|---|
| `cplx_dot()`, `cplx_dot_diff()`, `cplx_pow_sum()`, `cplx_lms()` | `dsp/cplx_vec.h` | `vec4` |
| The V.34 and V.32 equalizers and the interpolators | `dsp/qam.cpp` | `vec4` |
| The PCM equalizer of V.90 | `dsp/pcm_eq.h` | `vec4` |
| The V.90 interpolator | `dsp/v90a.cpp` | `vec4` |
| The V.22 filter | `dsp/dp_v22.cpp` | `vec4` |
| The resampler | `dsp/dsp_util.cpp` | `vec4` |
| `GoertzelBank<N>`: `CallerListen` (17 tones) and `CngDetect` (4 tones) | `dsp/dsp.h` | `vec4` |
| `lerp_dot()` (the V.ARC resampler) | `dsp/varc_pace.cpp` | `vec2d` |
| The matched filters of `ScRx::feed()` and the pulse filter of `ScTx::next()` (V.ARC/QAM and V.ARC/PCM) | `dsp/varc_sc.cpp` | `vec2d` |

`GoertzelBank<N>` keeps each value of its N filters in an array, with one
element for each filter. One `vec4` operation thus steps four filters.
Before this change, `CallerListen` stepped 17 `Goertzel` filters one at a
time for each sample.

## Measurements

The measurements are from `dmodem_bench` on one x86-64 core (Clang 18,
`RelWithDebInfo`). Each value is the fastest of 5 runs. The runs of the
two builds were interleaved. All fingerprints are the same as the
fingerprints of the build before the change.

### Clang and GCC (the `vector` form)

Before this change, the compiler already used SSE2 for most of these
loops. The new code thus gives the most gain where the old code did not
use vectors: the tone detectors of the handshake and the V.ARC filters.

| Case | Line time | Before (s) | After (s) | Speed |
|---|---|---|---|---|
| `varc_dmt48`, handshake only | 20 s | 0.177 | 0.137 | 1.29x |
| `varc_pcm48`, handshake only | 20 s | 0.385 | 0.337 | 1.14x |
| `varc_qam48`, handshake only | 20 s | 0.549 | 0.480 | 1.14x |
| `v92`, handshake only | 20 s | 0.157 | 0.149 | 1.05x |
| `varc_pcm48` | 60 s | 4.038 | 3.770 | 1.07x |
| All other cases | 60 s | | | 0.96x to 1.02x (the noise of the measurement) |

Callgrind counts 33 % fewer instructions in the first 10 s of
`varc_dmt48` and 6 % fewer in the first 10 s of `v92`.

### Microsoft's compiler (the `intrin` form)

Before this change, a build with Microsoft's compiler used the array form
(no vector instructions). We do not have Microsoft's compiler on Linux.
Thus we compared two Clang builds: the old code with
`DMODEM_VEC4_SCALAR`, and the new code with `DMODEM_SIMD_INTRIN`. Clang
can make vector instructions from some array loops, and Microsoft's
compiler makes fewer. Thus the gain with Microsoft's compiler can be
larger than this.

| Case | Before (s) | After (s) | Speed |
|---|---|---|---|
| `v90` | 0.654 | 0.458 | 1.43x |
| `v92` | 0.737 | 0.573 | 1.29x |
| `v22bis` | 0.078 | 0.065 | 1.20x |
| `v34` | 0.512 | 0.433 | 1.18x |
| `v32bis` | 0.213 | 0.197 | 1.08x |
| `varc_qam48` | 6.921 | 6.492 | 1.07x |
| `fax_v17` | 0.237 | 0.226 | 1.05x |

### Wider vector units

We also compiled the whole library with `-mavx2 -mno-fma`. The fingerprints
did not change, but the CPU time did not decrease (15.6 s in all, 15.0 s
without AVX2). The loops above add their terms in chains that depend on
the last sum, thus a wider unit does not make them faster. A runtime
selection of AVX2 is thus not part of this change.

### Loops that this change does not use

Some loops add all their terms into one sum, for example
`V34Echo::run()` (`dsp/dp_v34.cpp`). A vector loop must use more than
one partial sum. This changes the order of the sum, and thus the last
bits of the result and the fingerprints. These loops stay as they are.
