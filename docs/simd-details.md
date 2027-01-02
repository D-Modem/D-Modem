# Vector instructions (SIMD): technical details

This page gives the details of `dsp/simd.h` and `dsp/dsp_kernels.h`. For
the overview, refer to
[simd.md](simd.md).

## The forms

| Form | Selected when | Types | `DMODEM_SIMD_FORM` |
|---|---|---|---|
| Vector extension | GCC or Clang (`__GNUC__`, `__clang__`) | `__attribute__((vector_size(16)))` of `f32` and of `f64` | `"vector"` |
| Intrinsics | Microsoft's compiler with `_M_X64`, or with `_M_IX86_FP` 2 or more (`/arch:SSE2`) | `struct { __m128 v; }` and `struct { __m128d v; }` | `"intrin"` |
| NEON intrinsics | GCC (not Clang) with `__arm__` and `__ARM_NEON` (32-bit ARM with NEON). Only `vec4`: `vec2d` stays on the vector extension. | `struct { float32x4_t v; }` and the vector extension of `f64` | `"neon"` |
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

GCC on 32-bit ARM does not use NEON for a vector of `f32`, because
NEON changes denormals to zero. GCC uses NEON only with
`-funsafe-math-optimizations`, which also lets GCC change the order of
the sums. Thus the `neon` form uses the NEON intrinsics for `vec4`
(`vaddq_f32()`, `vmulq_f32()`). Clang uses NEON for the vector extension,
thus Clang keeps the `vector` form. NEON on 32-bit ARM has no `f64`
operations, thus `vec2d` uses the VFP in each form.

A build for the G3 and the G4 together uses the FPU in this form. The
`altivec` set of `dsp_kernels.h` gives the G4 its AltiVec unit at run
time (see below).

## The sets of instructions (`dsp_kernels.h`)

The hot loops of the pumps are in one file, `dsp/dsp_kernels_impl.h`.
The code calls them with `DSPK(name)(...)`. Each loop has its partial
sums in `vec4` or `vec2d` elements, thus each set gives the same order of
operations.

| File | Contents |
|---|---|
| `dsp/dsp_kernels.h` | `DSPK()`, the table type `DspKernels`, `dsp_kernels_select()` |
| `dsp/dsp_kernels_impl.h` | The loops (one copy of the code) |
| `dsp/dsp_kernels.cpp` | The `base` set, and the selection at the start |
| `dsp/dsp_kernels_sse.cpp`, `dsp_kernels_sse2.cpp` | The x86 sets: the same code, compiled for SSE or SSE2 (`#pragma clang attribute` or `#pragma GCC target`) |
| `dsp/dsp_kernels_altivec.cpp` | The PowerPC set: the same code, compiled for AltiVec (Clang: the pragma; GCC: `-maltivec` from `dsp/CMakeLists.txt`) |
| `dsp/dsp_kernels_neon.cpp` | The 32-bit ARM set: the same code, compiled with `-mfpu=neon` (`dmodem_kernel_flags()` in `dsp/CMakeLists.txt`) |
| `dsp/dsp_kernels_table.h` | The table of one set |

### One set or more

A build has more than one set (`DMODEM_KERNEL_DISPATCH`) when GCC or Clang
compiles for 32-bit x86 without SSE2, for 32-bit PowerPC without
AltiVec, or for 32-bit ARM with a hardware FPU and without NEON (for
example, Debian `armhf`: ARMv7 and VFPv3-D16). A build for software
floating point (`__SOFTFP__`, Debian `armel`) has one set. Then `DSPK(name)` calls through the table of the set in use.

All other builds have one set. Then `DSPK(name)` calls the inline function
direct, and the compiler can put it into the loop that calls it.
`-DDMODEM_KERNEL_DISPATCH=1` makes a build with all the sets of its
target, to test the selection on any computer.

### The selection

At the start, `dsp_kernels.cpp` selects the best set that the CPU has:

| Target | How the program finds the vector unit |
|---|---|
| x86 | `CPUID` (`__get_cpuid()`, which first checks if the CPU has `CPUID`: an early i486 does not). On Windows, also `IsProcessorFeaturePresent()` (`PF_XMMI_INSTRUCTIONS_AVAILABLE`, `PF_XMMI64_INSTRUCTIONS_AVAILABLE`), which tells if the system saves the SSE registers. The program finds this function at run time, because Windows 95 does not have it. |
| PowerPC, Mac OS X | `sysctlbyname("hw.vectorunit")` |
| PowerPC, Linux | `getauxval(AT_HWCAP)` and `PPC_FEATURE_HAS_ALTIVEC` |
| PowerPC, the classic Mac OS | Not examined: the `base` set |
| 32-bit ARM, Linux and Android (API 18 and later) | `getauxval(AT_HWCAP)` and the NEON bit (`HWCAP_ARM_NEON`, `HWCAP_NEON`, or bit 12) |
| 32-bit ARM, other systems | Not examined: the `base` set |

`DMODEM_SIMD=<name>` selects a lower set. A set that the CPU does not
have is not selected. `dmodem_bench` writes the name of the set to
stderr.

### Tests of the sets

`kernels_test` compares each loop of each set that the CPU has with the
`base` set, over five sets of data and lengths from 3 to 64. Where the
FPU calculates in the type of its operands, the results must be the same
bit for bit. Where the `base` set uses the x87, a relative error of
0.0001 is permitted.

The workflow `.github/workflows/simd.yml` runs `kernels_test` on emulated
CPUs (qemu-user). We ran the same tests:

| Build | Emulated CPU | Set selected | `kernels_test` |
|---|---|---|---|
| `-m32 -march=i486` | Pentium II (`-cpu pentium2`) | `base` (x87) | Pass |
| `-m32 -march=i486` | Pentium III (`-cpu pentium3`) | `sse` | Pass |
| `-m32 -march=i486` | The host (x86-64) | `sse2` | Pass |
| PowerPC, `-mcpu=750` | G3 (`-cpu 750`) | `base` (FPU) | Pass, bit for bit |
| PowerPC, `-mcpu=750` | G4 (`-cpu 7400`) | `altivec` | Pass, bit for bit |
| `armhf` (ARMv7, VFPv3-D16) | Cortex-R5F (`-cpu cortex-r5f`, no NEON) | `base` (VFP) | Pass |
| `armhf` (ARMv7, VFPv3-D16) | Cortex-A8 (`-cpu cortex-a8`) | `neon` | Pass, bit for bit |
| `armhf` (ARMv7, VFPv3-D16) | Cortex-A15 (`-cpu cortex-a15`) | `neon` | Pass, bit for bit |

On the emulated G4, `dmodem_bench -s 15 v34 v32bis` gave the same
fingerprints with `base` and `altivec`. On the emulated Cortex-A8,
`dmodem_bench -s 15` (all 12 cases) gave the same fingerprints with
`base` and `neon`.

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
6. Put a new hot loop in `dsp/dsp_kernels_impl.h`, add it to
   `DspKernels` and to `dsp_kernels_table.h`, and add it to
   `dsp/test/kernels_test.cpp`. Then all the sets have it.

## The code that uses the loops

| Code | File | Loops (`dsp_kernels_impl.h`) |
|---|---|---|
| `cplx_dot()`, `cplx_dot_diff()`, `cplx_pow_sum()`, `cplx_lms()` (the V.34, V.32 and V.22 equalizers) | `dsp/cplx_vec.h` | `cdot`, `cdot_diff`, `cpow_sum`, `clms` |
| `QamTx::out()`, `QamRx::mf_dot()` | `dsp/qam.cpp` | `lerp_dot_split` |
| The PCM equalizer of V.90 | `dsp/pcm_eq.h` | `dot_rev`, `pow_rev`, `axpy_rev`, `axpy_slope_rev` |
| The V.90 interpolator | `dsp/v90a.cpp` | `lerp_dot` |
| The V.22 filter | `dsp/dp_v22.cpp` | `dot_split` |
| The resampler | `dsp/dsp_util.cpp` | `dot`, `dot2` |
| `GoertzelBank<N>`: `CallerListen` (17 tones) and `CngDetect` (4 tones) | `dsp/dsp.h` | `goertzel` |
| `V34Echo::run()` (the V.34 and V.32bis echo canceller) | `dsp/dp_v34.cpp` | `dot_pow`, `dot_even`, `dot2_pow`, `axpy`, `axpy_rot` |
| `V34Rx::ls_collect()` (the least squares training of V.34) | `dsp/v34_modem.cpp` | `ls_rank1` |
| `lerp_dot()` (the V.ARC resampler) | `dsp/varc_pace.cpp` | `lerp_dot_d` |
| `ScRx::feed()`, `ScTx::next()` (V.ARC/QAM and V.ARC/PCM) | `dsp/varc_sc.cpp` | `dot_d`, `dot_cd`, `dot_d_sym`, `dot_cd_sym` |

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

### The echo canceller (four partial sums)

Before, `V34Echo::run()` added all the terms of each sum into one value,
and read its history through a ring index (`& mask`) for each term. Now
the history (`hist`, `hq`) is newest first, with a copy of its first
`EC_MIRROR` values after its end, thus each window is one run of memory.
Each sum has four partial sums. This changes the order of the additions,
thus the last bits of the canceller's output can change.

Callgrind counts 4.3 times fewer instructions in `V34Echo::run()` (151
million to 35 million in the first 20 s of `v34`).

To find a change in the modem's performance, we made 48 calls with line
noise (`dmodem_bench -s 30 -n <level> -S <seed>`: `v34`, `v32bis`, `v90`
and `v92`, at -48 and -42 dBm0, seeds 1 to 6) with the old and the new
code. All 48 calls gave the same rates, the same received bytes and the
same fingerprints. The quick tests (also the recorded transcripts of
`CoreEquiv.SameTranscript`) did not change.

### A 32-bit build for the i486

This build has the three x86 sets. Each value is the fastest of 3 runs
on one core of an x86-64 CPU (thus the `base` set runs on the x87 of a
new CPU, not of a 486).

| Case | `base` (x87) (s) | `sse` (s) | `sse2` (s) | `sse2` speed |
|---|---|---|---|---|
| `v90` | 2.322 | 1.497 | 1.490 | 1.56x |
| `v22bis` | 0.277 | 0.158 | 0.156 | 1.78x |
| `v34` | 2.697 | 1.971 | 2.006 | 1.34x |
| `v32bis` | 0.572 | 0.453 | 0.462 | 1.24x |
| `varc_qam48` | 17.524 | 17.520 | 14.094 | 1.24x |
| `v92` | 1.974 | 1.733 | 1.730 | 1.14x |
| `fax_v17` | 0.499 | 0.440 | 0.440 | 1.13x |
| `varc_g711` | 0.566 | 0.534 | 0.521 | 1.09x |

The `sse` set has no `f64` vectors, thus the V.ARC cases get most of
their gain from `sse2`.

The x87 calculates in wider registers, thus the fingerprints of `base`
are different from those of `sse` and `sse2`. The fingerprints of `sse`
and `sse2` are the same. With line noise (`v34`, `v32bis`, `v92`, -48
dBm0, seeds 1 to 3), the three sets gave the same rates and the same
received bytes, also the same as the 64-bit build.

### x86-64 after the second change

The x86-64 build has one set, and its loops stay inline. Callgrind counts
6 % fewer instructions in the first 20 s of `varc_g711` and 15 % fewer in
the first 30 s of `varc_dmt48`. The CPU time of the full 60 s calls
changed by less than the noise of the measurement on our computer.
