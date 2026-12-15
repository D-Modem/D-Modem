/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    Sums over arrays of complex values, with four partial sums
 *    (dsp_kernels.h): for the equalisers.  A sum here adds element i
 *    into partial sum i % 4, each in the order of i, then gives
 *    (s0 + s1) + (s2 + s3) and adds the elements that are left over (n
 *    not a multiple of four) one at a time.
 */

#ifndef DSP_CPLX_VEC_H
#define DSP_CPLX_VEC_H

#include "dm_types.h"
#include "dsp.h"
#include "dsp_kernels.h"

namespace dsp {

/* returns the sum of a[i] * b[i], i 0 to n - 1 */
static inline cplx cplx_dot(const cplx *a, const cplx *b, s32 n)
{
	f32 out[2];
	DSPK(cdot)(&a[0].re, &b[0].re, n, out);
	return cplx_make(out[0], out[1]);
}

/* returns the sum of a[i] * (b[i - 1] - b[i + 1]), i 0 to n - 1 (b
   has an element before b[0] and one after b[n - 1]) */
static inline cplx cplx_dot_diff(const cplx *a, const cplx *b, s32 n)
{
	f32 out[2];
	DSPK(cdot_diff)(&a[0].re, &b[0].re, n, out);
	return cplx_make(out[0], out[1]);
}

/* returns the sum of |a[i]|^2, i 0 to n - 1 (the partial sums here:
   the real parts and the imaginary parts of the even and of the odd
   elements) */
static inline f32 cplx_pow_sum(const cplx *a, s32 n)
{
	return DSPK(cpow_sum)(&a[0].re, n);
}

/* an LMS step: w[i] += mu * e * conj(x[i]), i 0 to n - 1.  Each
   element on its own: the same values as one at a time */
static inline void cplx_lms(cplx *w, const cplx *x, cplx e, f32 mu, s32 n)
{
	DSPK(clms)(&w[0].re, &x[0].re, e.re, e.im, mu, n);
}

} // namespace dsp

#endif
