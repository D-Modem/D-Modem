# Vector instructions (SIMD)

The data pumps do most of their work in a small number of loops: filters,
equalizers and tone detectors. `dsp/simd.h` gives these loops two small
vector types:

| Type | Contents |
|---|---|
| `vec4` | Four `f32` values |
| `vec2d` | Two `f64` values |

One vector operation does the same operation on each element. Thus one
instruction of the vector unit of the CPU can do the work of two or four
FPU instructions.

## How the build selects the form

`simd.h` has four forms of the types. The build selects one form when it
compiles:

| Form | Compiler and CPU | What does the work |
|---|---|---|
| `vector` | GCC and Clang, all targets | The vector unit (SSE, SSE2, NEON, AltiVec, VSX). If the target has no vector unit (i486, PowerPC G3), the FPU. |
| `neon` | GCC on 32-bit ARM with NEON | The NEON intrinsics for `vec4`. GCC does not use NEON for the `vector` form on this target. |
| `intrin` | Microsoft's compiler on x86 (SSE2) and x64 | The SSE and SSE2 intrinsics. |
| `scalar` | All other compilers and CPUs | The FPU, one element at a time. |

The old CPUs that do not have a vector unit use their FPU. The build never
uses software floating point.

## Sets of instructions at run time

Some CPUs of one target have a vector unit and some do not. For example,
the `win98` build is for the i486, but many Windows 98 computers have a
Pentium III (SSE) or a Pentium 4 (SSE2). A Mac OS X build for PowerPC
operates on the G3 (no AltiVec) and on the G4 (AltiVec). A Debian
`armhf` build operates on ARM CPUs with and without NEON.

For these targets, `dsp/dsp_kernels.h` has each loop in more than one set
of instructions. At the start, the program examines the CPU and selects
the best set:

| Target | Sets, the best last |
|---|---|
| 32-bit x86 without SSE2 (`win98`, `win32-picolibc`) | `base` (x87 FPU), `sse` (Pentium III, Athlon XP), `sse2` (Pentium 4 and later) |
| 32-bit PowerPC without AltiVec | `base` (FPU, G3), `altivec` (G4, G5) |
| 32-bit ARM without NEON (Debian `armhf`, Raspberry Pi OS) | `base` (VFP), `neon` (Cortex-A8 and later, Raspberry Pi 2 and later) |
| All other targets | One set (the vector unit of the target) |

On Windows, the program also makes sure that the system saves the SSE
registers. Windows 95 does not, thus it uses the `base` set. To select a
lower set, set the environment variable `DMODEM_SIMD` to its name.

MMX and 3DNow! are not used. MMX has only integer operations, and the
pumps calculate with floating point numbers. Clang and GCC do not make
3DNow! code from vector loops.

## The results are the same in each form

Each operation is done on each element on its own. The order of each sum
is the order that the loop gives, not the order of the form. Thus the
forms give the same results bit for bit. `dmodem_bench` gives the same
fingerprints with each form ([benchmark.md](benchmark.md)).

The test programs `simd_test_vector`, `simd_test_scalar` and (on x86)
`simd_test_intrin` make sure of this. Each program compares one form with
plain code on the FPU. `kernels_test` compares each set of
`dsp_kernels.h` with the `base` set.

The x87 FPU is different: it calculates in wider registers. Thus on a
32-bit x86 build, the `base` set and the SSE sets can give different last
bits. The calls give the same rates and the same data
([simd-details.md](simd-details.md)).

The NEON unit of a 32-bit ARM CPU changes very small values (denormals)
to zero. The pumps do not keep these values in their sums, thus the
`base` and `neon` sets give the same fingerprints
([floating-point.md](floating-point.md)).

## More information

For the code that uses the types, the rules for new code and the
measurements, refer to [simd-details.md](simd-details.md).
