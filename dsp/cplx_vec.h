/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    Sums over arrays of complex values, with four partial sums (vec4.h):
 *    for the equalisers.  A sum here adds element i into partial sum
 *    i % 4, each in the order of i, then gives (s0 + s1) + (s2 + s3) and
 *    adds the elements that are left over (n not a multiple of four) one
 *    at a time.
 */

#ifndef DSP_CPLX_VEC_H
#define DSP_CPLX_VEC_H

#include "dm_types.h"
#include "dsp.h"
#include "vec4.h"

namespace dsp {

/* returns the sum of a[i] * b[i], i 0 to n - 1 */
static inline cplx cplx_dot(const cplx *a, const cplx *b, s32 n)
{
	vec4 sr = vec4_splat(0), si = vec4_splat(0);
	s32 i = 0;
	for (; i + 4 <= n; i += 4) {
		vec4 ar, ai, br, bi;
		vec4_load2(&a[i].re, &ar, &ai);
		vec4_load2(&b[i].re, &br, &bi);
		sr = sr + (ar * br - ai * bi);
		si = si + (ar * bi + ai * br);
	}
	cplx out = cplx_make(vec4_sum(sr), vec4_sum(si));
	for (; i < n; i++)
		out = cplx_add(out, cplx_mul(a[i], b[i]));
	return out;
}

/* returns the sum of a[i] * (b[i - 1] - b[i + 1]), i 0 to n - 1 (b
   has an element before b[0] and one after b[n - 1]) */
static inline cplx cplx_dot_diff(const cplx *a, const cplx *b, s32 n)
{
	vec4 sr = vec4_splat(0), si = vec4_splat(0);
	s32 i = 0;
	for (; i + 4 <= n; i += 4) {
		vec4 ar, ai, pr, pi, qr, qi;
		vec4_load2(&a[i].re, &ar, &ai);
		vec4_load2(&b[i - 1].re, &pr, &pi);
		vec4_load2(&b[i + 1].re, &qr, &qi);
		const vec4 br = pr - qr, bi = pi - qi;
		sr = sr + (ar * br - ai * bi);
		si = si + (ar * bi + ai * br);
	}
	cplx out = cplx_make(vec4_sum(sr), vec4_sum(si));
	for (; i < n; i++)
		out = cplx_add(out, cplx_mul(a[i],
					     cplx_sub(b[i - 1], b[i + 1])));
	return out;
}

/* returns the sum of |a[i]|^2, i 0 to n - 1 (the partial sums here:
   the real parts and the imaginary parts of the even and of the odd
   elements) */
static inline float cplx_pow_sum(const cplx *a, s32 n)
{
	vec4 s = vec4_splat(0);
	s32 i = 0;
	for (; i + 2 <= n; i += 2) {
		const vec4 v = vec4_load(&a[i].re);
		s = s + v * v;
	}
	float out = vec4_sum(s);
	for (; i < n; i++)
		out += cplx_pow(a[i]);
	return out;
}

/* an LMS step: w[i] += mu * e * conj(x[i]), i 0 to n - 1.  Each
   element on its own: the same values as one at a time */
static inline void cplx_lms(cplx *w, const cplx *x, cplx e, float mu, s32 n)
{
	/* e * conj(x): (e.re x.re + e.im x.im, e.im x.re - e.re x.im) */
	float e1[4] = { e.re, -e.re, e.re, -e.re };
	const vec4 v1 = vec4_load(e1), v2 = vec4_splat(e.im);
	const vec4 mv = vec4_splat(mu);
	s32 i = 0;
	for (; i + 2 <= n; i += 2) {
		const vec4 xv = vec4_load(&x[i].re);
		const vec4 g = xv * v1 + vec4_swap2(xv) * v2;
		vec4_store(&w[i].re, vec4_load(&w[i].re) + mv * g);
	}
	for (; i < n; i++) {
		cplx g = cplx_mulc(e, x[i]);
		w[i].re += mu * g.re;
		w[i].im += mu * g.im;
	}
}

} // namespace dsp

#endif
