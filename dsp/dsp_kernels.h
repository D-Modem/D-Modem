/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dsp_kernels.h - the vector loops of the pumps (filters, equalizers,
 *    echo cancellers, tone detectors), for each set of instructions of
 *    the CPU.  Call them through DSPK(name)(arguments).
 *
 *    One set (most builds): the build's target has its vector unit
 *    (x86-64 and SSE2, arm64 and NEON, a 32-bit x86 build for SSE2), or
 *    the build is for Microsoft's compiler.  DSPK(name) is then a direct
 *    call of an inline function, as before.
 *
 *    More than one set (DMODEM_KERNEL_DISPATCH): a GCC or Clang build
 *    whose target can lack the vector unit of some of its CPUs:
 *
 *      32-bit x86 without SSE2: "base" (the x87 FPU), "sse" (Pentium
 *        III, Athlon XP: vec4 on SSE, vec2d on the x87) and "sse2"
 *        (Pentium 4 and later)
 *      32-bit PowerPC without AltiVec: "base" (the FPU, G3) and
 *        "altivec" (G4, G5)
 *      32-bit ARM with a hardware FPU and without NEON (Debian's armhf,
 *        Raspberry Pi OS): "base" (the VFP) and "neon" (Cortex-A8 and
 *        later; vec4 on NEON, vec2d on the VFP)
 *
 *    dsp_kernels.cpp then examines the CPU (and, on Windows, the system)
 *    once at the start and selects the best set.  The environment
 *    variable DMODEM_SIMD=<name> selects a lower set (for tests).
 *    (DSPK_ALTIVEC_FILE: dsp_kernels_altivec.cpp, which GCC compiles with
 *    -maltivec, is part of a build without AltiVec.  DSPK_NEON_FILE:
 *    dsp_kernels_neon.cpp, compiled with -mfpu=neon, is part of a build
 *    without NEON.)
 *    DMODEM_KERNEL_DISPATCH=1 (a compiler definition) also builds all
 *    the sets of the target where one is sufficient, to test the
 *    selection.
 *
 *    The sets give the same results bit for bit where the FPU
 *    calculates in the type of its operands (not the x87: refer to
 *    docs/floating-point.md).
 */

#ifndef DSP_KERNELS_H
#define DSP_KERNELS_H

#include "dm_types.h"

#if !defined(DMODEM_KERNEL_DISPATCH) && !defined(DMODEM_SIMD_SCALAR) && \
	!defined(DMODEM_SIMD_INTRIN) && \
	(defined(__GNUC__) || defined(__clang__)) && \
	((defined(__i386__) && !defined(__SSE2__)) || \
	 ((defined(__powerpc__) || defined(__ppc__)) && \
	  !defined(__powerpc64__) && !defined(__ppc64__) && \
	  (!defined(__ALTIVEC__) || defined(DSPK_ALTIVEC_FILE))) || \
	 (defined(__arm__) && !defined(__SOFTFP__) && \
	  (!defined(__ARM_NEON) || defined(DSPK_NEON_FILE))))
#define DMODEM_KERNEL_DISPATCH 1
#endif
#if defined(DMODEM_KERNEL_DISPATCH) && !DMODEM_KERNEL_DISPATCH
#undef DMODEM_KERNEL_DISPATCH
#endif

#ifndef DMODEM_KERNEL_DISPATCH

#include "simd.h"
#define DSPK_NS kern
#define DSPK_FN static inline
#include "dsp_kernels_impl.h"
#undef DSPK_NS
#undef DSPK_FN

/* the loop name of the one set */
#define DSPK(name) ::dsp::kern::name

namespace dsp {
/* the name of the set of instructions in use */
static inline const char *dsp_kernels_name() { return DMODEM_SIMD_FORM; }
}

#else

namespace dsp {

/* the loops of one set of instructions (dsp_kernels_impl.h has what
   each does) */
struct DspKernels {
	const char *name;
	f32 (*dot)(const f32 *, const f32 *, s32);
	void (*dot2)(const f32 *, const f32 *, const f32 *, s32, f32 *);
	f32 (*dot_rev)(const f32 *, const f32 *, s32);
	f32 (*pow_rev)(const f32 *, s32);
	void (*axpy_rev)(f32 *, f32, const f32 *, s32);
	f32 (*axpy_slope_rev)(f32 *, f32, bool, const f32 *, s32);
	void (*dot_split)(const f32 *, const f32 *, const f32 *, s32, f32 *);
	void (*lerp_dot_split)(const f32 *, const f32 *, f32, const f32 *,
			       const f32 *, s32, f32 *);
	f32 (*lerp_dot)(const f32 *, const f32 *, f32, const f32 *, s32);
	void (*cdot)(const f32 *, const f32 *, s32, f32 *);
	void (*cdot_diff)(const f32 *, const f32 *, s32, f32 *);
	f32 (*cpow_sum)(const f32 *, s32);
	void (*clms)(f32 *, const f32 *, f32, f32, f32, s32);
	void (*goertzel)(const f32 *, f32 *, f32 *, s32, f32);
	void (*dot_pow)(const f32 *, const f32 *, s32, f32 *);
	f32 (*dot_even)(const f32 *, const f32 *, s32);
	void (*dot2_pow)(const f32 *, const f32 *, const f32 *, s32, f32 *);
	void (*axpy)(f32 *, f32, const f32 *, s32);
	void (*axpy_rot)(f32 *, f32, f32, f32, const f32 *, const f32 *,
			 s32);
	f64 (*lerp_dot_d)(const f64 *, const f64 *, const f64 *, s32, f64);
	f64 (*dot_d)(const f64 *, const f64 *, s32);
	void (*dot_cd)(const f64 *, const f64 *, s32, f64 *);
	f64 (*dot_d_sym)(const f64 *, const f64 *, s32, f64);
	void (*dot_cd_sym)(const f64 *, const f64 *, s32, f64 *);
	void (*ls_rank1)(f64 *, f64 *, const f32 *, f32, f32, s32);
};

/* the set in use: the base set until dsp_kernels.cpp selects one at the
   start */
extern const DspKernels *dsp_kernels_active;

/* the name of the set of instructions in use */
static inline const char *dsp_kernels_name()
{
	return dsp_kernels_active->name;
}

/* the sets that the build has (dsp_kernels.cpp); a set that the target
   cannot have is a null pointer */
const DspKernels *dsp_kernels_find(const char *name);

/* selects the set of name (DMODEM_SIMD's names) if the build and the
   CPU have it; returns 0, or -1 (the set does not change) */
s32 dsp_kernels_select(const char *name);

} // namespace dsp

#define DSPK(name) (::dsp::dsp_kernels_active->name)

#endif

/*
 *    The sums of the filters, on the loops of the set in use.  Each sum
 *    is two partial sums: the terms of even j in the first and of odd j
 *    in the second, added at the end.  A term left over (an odd count)
 *    goes to the first.
 */

#ifdef __cplusplus
#include <complex>

namespace dsp {

/* returns the doubles of the complex values at m */
static inline const f64 *cd_ptr(const std::complex<f64> *m)
{
	return reinterpret_cast<const f64 *>(m);
}

/* returns the sum of h[j] * m[j], j 0 to len - 1 */
static inline f64 dot_real(const f64 *h, const f64 *m, size_t len)
{
	return DSPK(dot_d)(h, m, static_cast<s32>(len));
}

/* returns the sum of h[j] * m[j], j 0 to len - 1, h real */
static inline std::complex<f64> dot_cplx(const f64 *h,
					 const std::complex<f64> *m,
					 size_t len)
{
	f64 y[2];
	DSPK(dot_cd)(h, cd_ptr(m), static_cast<s32>(len), y);
	return std::complex<f64>(y[0], y[1]);
}

/* returns y0 plus the sum of h[j] * (m[mid - j] + m[mid + j]), j 1 to
   mid - 1 (a filter that is the same each side of its middle) */
static inline f64 dot_real_sym(const f64 *h, const f64 *m, size_t mid,
			       f64 y0)
{
	return DSPK(dot_d_sym)(h, m, static_cast<s32>(mid), y0);
}

/* the complex form of dot_real_sym() */
static inline std::complex<f64> dot_cplx_sym(const f64 *h,
					     const std::complex<f64> *m,
					     size_t mid, std::complex<f64> y)
{
	f64 v[2] = { y.real(), y.imag() };
	DSPK(dot_cd_sym)(h, cd_ptr(m), static_cast<s32>(mid), v);
	return std::complex<f64>(v[0], v[1]);
}

} // namespace dsp
#endif

#endif
