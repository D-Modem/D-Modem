/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dsp_kernels_impl.h - the bodies of the vector loops of the pumps
 *    (dsp_kernels.h).  This file has no include guard: a file includes
 *    it with these macros set:
 *
 *      DSPK_NS     the namespace of the functions (one for each set of
 *                  instructions)
 *      DSPK_FN     the start of each definition ("static inline" when
 *                  the calls go to the functions direct, empty in a
 *                  file of one set of instructions)
 *
 *    The file that includes it must include simd.h first.  Complex
 *    values are pairs of f32 (re, im) or of f64.
 *
 *    Each loop keeps its partial sums in the elements of a vec4 or a
 *    vec2d.  The order of each sum is the same in each set of
 *    instructions (simd.h).
 */

namespace dsp {
namespace DSPK_NS {

/* returns the sum of a[i] * b[i], i 0 to n - 1 (n a multiple of 4) */
DSPK_FN f32 dot(const f32 *a, const f32 *b, s32 n)
{
	vec4 y = vec4_splat(0);
	for (s32 i = 0; i < n; i += 4)
		y = y + vec4_load(a + i) * vec4_load(b + i);
	return vec4_sum(y);
}

/* out[k] gets the sum of ak[i] * b[i], i 0 to n - 1 (n a multiple of
   4) */
DSPK_FN void dot2(const f32 *a0, const f32 *a1, const f32 *b, s32 n,
		  f32 out[2])
{
	vec4 y0 = vec4_splat(0), y1 = y0;
	for (s32 i = 0; i < n; i += 4) {
		const vec4 bv = vec4_load(b + i);
		y0 = y0 + vec4_load(a0 + i) * bv;
		y1 = y1 + vec4_load(a1 + i) * bv;
	}
	out[0] = vec4_sum(y0);
	out[1] = vec4_sum(y1);
}

/* returns the sum of c[i] * x[-i], i 0 to n - 1 (n a multiple of 4) */
DSPK_FN f32 dot_rev(const f32 *c, const f32 *x, s32 n)
{
	vec4 y = vec4_splat(0);
	for (s32 i = 0; i < n; i += 4)
		y = y + vec4_load(c + i) * vec4_load_rev(x - i);
	return vec4_sum(y);
}

/* returns the sum of x[-i]^2, i 0 to n - 1 (n a multiple of 4) */
DSPK_FN f32 pow_rev(const f32 *x, s32 n)
{
	vec4 p = vec4_splat(0);
	for (s32 i = 0; i < n; i += 4) {
		const vec4 xv = vec4_load_rev(x - i);
		p = p + xv * xv;
	}
	return vec4_sum(p);
}

/* c[i] += g * x[-i], i 0 to n - 1 (n a multiple of 4) */
DSPK_FN void axpy_rev(f32 *c, f32 g, const f32 *x, s32 n)
{
	const vec4 gv = vec4_splat(g);
	for (s32 i = 0; i < n; i += 4)
		vec4_store(c + i, vec4_load(c + i) + gv * vec4_load_rev(x - i));
}

/* with adapt, c[i] += g * x[-i] first; then returns the sum of
   c[i] * x[1 - i] less the sum of c[i] * x[-1 - i] (n a multiple of
   4) */
DSPK_FN f32 axpy_slope_rev(f32 *c, f32 g, bool adapt, const f32 *x, s32 n)
{
	const vec4 gv = vec4_splat(g);
	vec4 yp = vec4_splat(0), ym = yp;
	for (s32 i = 0; i < n; i += 4) {
		vec4 cv = vec4_load(c + i);
		if (adapt) {
			cv = cv + gv * vec4_load_rev(x - i);
			vec4_store(c + i, cv);
		}
		yp = yp + cv * vec4_load_rev(x + 1 - i);
		ym = ym + cv * vec4_load_rev(x - 1 - i);
	}
	return vec4_sum(yp) - vec4_sum(ym);
}

/* out gets the sums of h[i] * xr[i] and of h[i] * xi[i], i 0 to n - 1
   (n a multiple of 4) */
DSPK_FN void dot_split(const f32 *h, const f32 *xr, const f32 *xi, s32 n,
		       f32 out[2])
{
	vec4 re = vec4_splat(0), im = re;
	for (s32 i = 0; i < n; i += 4) {
		const vec4 hv = vec4_load(h + i);
		re = re + hv * vec4_load(xr + i);
		im = im + hv * vec4_load(xi + i);
	}
	out[0] = vec4_sum(re);
	out[1] = vec4_sum(im);
}

/* dot_split() with h[i] = a[i] + f (b[i] - a[i]) */
DSPK_FN void lerp_dot_split(const f32 *a, const f32 *b, f32 f, const f32 *xr,
			    const f32 *xi, s32 n, f32 out[2])
{
	const vec4 fv = vec4_splat(f);
	vec4 re = vec4_splat(0), im = re;
	for (s32 i = 0; i < n; i += 4) {
		const vec4 ha = vec4_load(a + i);
		const vec4 h = ha + fv * (vec4_load(b + i) - ha);
		re = re + h * vec4_load(xr + i);
		im = im + h * vec4_load(xi + i);
	}
	out[0] = vec4_sum(re);
	out[1] = vec4_sum(im);
}

/* returns the sum of (a[i] + f (b[i] - a[i])) x[i], i 0 to n - 1 (n a
   multiple of 4) */
DSPK_FN f32 lerp_dot(const f32 *a, const f32 *b, f32 f, const f32 *x, s32 n)
{
	const vec4 fv = vec4_splat(f);
	vec4 y = vec4_splat(0);
	for (s32 i = 0; i < n; i += 4) {
		const vec4 ha = vec4_load(a + i);
		y = y + (ha + fv * (vec4_load(b + i) - ha)) * vec4_load(x + i);
	}
	return vec4_sum(y);
}

/* out gets the sum of a[i] * b[i], i 0 to n - 1 (complex): element i in
   partial sum i % 4, then (s0 + s1) + (s2 + s3), then the rest one at a
   time */
DSPK_FN void cdot(const f32 *a, const f32 *b, s32 n, f32 out[2])
{
	vec4 sr = vec4_splat(0), si = sr;
	s32 i = 0;
	for (; i + 4 <= n; i += 4) {
		vec4 ar, ai, br, bi;
		vec4_load2(a + 2 * i, &ar, &ai);
		vec4_load2(b + 2 * i, &br, &bi);
		sr = sr + (ar * br - ai * bi);
		si = si + (ar * bi + ai * br);
	}
	f32 re = vec4_sum(sr), im = vec4_sum(si);
	for (; i < n; i++) {
		const f32 xr = a[2 * i], xi = a[2 * i + 1];
		const f32 yr = b[2 * i], yi = b[2 * i + 1];
		re = re + (xr * yr - xi * yi);
		im = im + (xr * yi + xi * yr);
	}
	out[0] = re;
	out[1] = im;
}

/* out gets the sum of a[i] * (b[i - 1] - b[i + 1]), i 0 to n - 1
   (complex; the partial sums of cdot()) */
DSPK_FN void cdot_diff(const f32 *a, const f32 *b, s32 n, f32 out[2])
{
	vec4 sr = vec4_splat(0), si = sr;
	s32 i = 0;
	for (; i + 4 <= n; i += 4) {
		vec4 ar, ai, pr, pi, qr, qi;
		vec4_load2(a + 2 * i, &ar, &ai);
		vec4_load2(b + 2 * (i - 1), &pr, &pi);
		vec4_load2(b + 2 * (i + 1), &qr, &qi);
		const vec4 br = pr - qr, bi = pi - qi;
		sr = sr + (ar * br - ai * bi);
		si = si + (ar * bi + ai * br);
	}
	f32 re = vec4_sum(sr), im = vec4_sum(si);
	for (; i < n; i++) {
		const f32 xr = a[2 * i], xi = a[2 * i + 1];
		const f32 yr = b[2 * (i - 1)] - b[2 * (i + 1)];
		const f32 yi = b[2 * (i - 1) + 1] - b[2 * (i + 1) + 1];
		re = re + (xr * yr - xi * yi);
		im = im + (xr * yi + xi * yr);
	}
	out[0] = re;
	out[1] = im;
}

/* returns the sum of |a[i]|^2, i 0 to n - 1 (complex; partial sums:
   the real parts and the imaginary parts of the even and of the odd
   elements) */
DSPK_FN f32 cpow_sum(const f32 *a, s32 n)
{
	vec4 s = vec4_splat(0);
	s32 i = 0;
	for (; i + 2 <= n; i += 2) {
		const vec4 v = vec4_load(a + 2 * i);
		s = s + v * v;
	}
	f32 out = vec4_sum(s);
	for (; i < n; i++)
		out += a[2 * i] * a[2 * i] + a[2 * i + 1] * a[2 * i + 1];
	return out;
}

/* an LMS step: w[i] += mu * e * conj(x[i]), i 0 to n - 1 (complex;
   each element on its own) */
DSPK_FN void clms(f32 *w, const f32 *x, f32 er, f32 ei, f32 mu, s32 n)
{
	/* e * conj(x): (e.re x.re + e.im x.im, e.im x.re - e.re x.im) */
	const f32 e1[4] = { er, -er, er, -er };
	const vec4 v1 = vec4_load(e1), v2 = vec4_splat(ei);
	const vec4 mv = vec4_splat(mu);
	s32 i = 0;
	for (; i + 2 <= n; i += 2) {
		const vec4 xv = vec4_load(x + 2 * i);
		const vec4 g = xv * v1 + vec4_swap2(xv) * v2;
		vec4_store(w + 2 * i, vec4_load(w + 2 * i) + mv * g);
	}
	for (; i < n; i++) {
		const f32 xr = x[2 * i], xi = x[2 * i + 1];
		const f32 gr = er * xr + ei * xi, gi = ei * xr - er * xi;
		w[2 * i] += mu * gr;
		w[2 * i + 1] += mu * gi;
	}
}

/* one sample x into lanes Goertzel filters (lanes a multiple of 4):
   s = x + coef s1 - s2, then s2 = s1 and s1 = s */
DSPK_FN void goertzel(const f32 *coef, f32 *s1, f32 *s2, s32 lanes, f32 x)
{
	const vec4 xv = vec4_splat(x);
	for (s32 k = 0; k < lanes; k += 4) {
		const vec4 a = vec4_load(s1 + k), b = vec4_load(s2 + k);
		vec4_store(s1 + k, xv + vec4_load(coef + k) * a - b);
		vec4_store(s2 + k, a);
	}
}

/* out gets the sum of w[i] * h[i] and the sum of h[i]^2, i 0 to n - 1
   (n a multiple of 4) */
DSPK_FN void dot_pow(const f32 *w, const f32 *h, s32 n, f32 out[2])
{
	vec4 e = vec4_splat(0), p = e;
	for (s32 i = 0; i < n; i += 4) {
		const vec4 hv = vec4_load(h + i);
		e = e + vec4_load(w + i) * hv;
		p = p + hv * hv;
	}
	out[0] = vec4_sum(e);
	out[1] = vec4_sum(p);
}

/* returns the sum of c[i] * h[2 i], i 0 to n - 1 (n a multiple of 4;
   h has 2 n values) */
DSPK_FN f32 dot_even(const f32 *c, const f32 *h, s32 n)
{
	vec4 y = vec4_splat(0);
	for (s32 i = 0; i < n; i += 4) {
		vec4 ev, od;
		vec4_load2(h + 2 * i, &ev, &od);
		y = y + vec4_load(c + i) * ev;
	}
	return vec4_sum(y);
}

/* out gets the sums of w[i] * h[i], of w[i] * q[i] and of h[i]^2, i 0
   to n - 1 (n a multiple of 4) */
DSPK_FN void dot2_pow(const f32 *w, const f32 *h, const f32 *q, s32 n,
		      f32 out[3])
{
	vec4 yh = vec4_splat(0), yq = yh, p = yh;
	for (s32 i = 0; i < n; i += 4) {
		const vec4 hv = vec4_load(h + i), wv = vec4_load(w + i);
		yh = yh + wv * hv;
		yq = yq + wv * vec4_load(q + i);
		p = p + hv * hv;
	}
	out[0] = vec4_sum(yh);
	out[1] = vec4_sum(yq);
	out[2] = vec4_sum(p);
}

/* w[i] += g * h[i], i 0 to n - 1 (n a multiple of 4) */
DSPK_FN void axpy(f32 *w, f32 g, const f32 *h, s32 n)
{
	const vec4 gv = vec4_splat(g);
	for (s32 i = 0; i < n; i += 4)
		vec4_store(w + i, vec4_load(w + i) + gv * vec4_load(h + i));
}

/* w[i] += g * (c h[i] - s q[i]), i 0 to n - 1 (n a multiple of 4) */
DSPK_FN void axpy_rot(f32 *w, f32 g, f32 c, f32 s, const f32 *h,
		      const f32 *q, s32 n)
{
	const vec4 gv = vec4_splat(g), cv = vec4_splat(c), sv = vec4_splat(s);
	for (s32 i = 0; i < n; i += 4)
		vec4_store(w + i, vec4_load(w + i) + gv *
			   (cv * vec4_load(h + i) - sv * vec4_load(q + i)));
}

/*
 *    f64.  Each sum is two partial sums (the elements of a vec2d), or
 *    four (two vec2d), as the loop says.
 */

/* returns ya + part (yb - ya), with ya the sum of x[j] * a[j] and yb
   the sum of x[j] * b[j], j 0 to n - 1: four partial sums each (j % 4),
   a term left over in the first, then (s0 + s1) + (s2 + s3) */
DSPK_FN f64 lerp_dot_d(const f64 *x, const f64 *a, const f64 *b, s32 n,
		       f64 part)
{
	vec2d a01 = vec2d_splat(0), a23 = a01, b01 = a01, b23 = a01;
	s32 j = 0;
	for (; j + 4 <= n; j += 4) {
		const vec2d x01 = vec2d_load(x + j), x23 = vec2d_load(x + j + 2);
		a01 = a01 + x01 * vec2d_load(a + j);
		a23 = a23 + x23 * vec2d_load(a + j + 2);
		b01 = b01 + x01 * vec2d_load(b + j);
		b23 = b23 + x23 * vec2d_load(b + j + 2);
	}
	f64 sa0 = vec2d_get(a01, 0), sb0 = vec2d_get(b01, 0);
	for (; j < n; j++) {
		sa0 += x[j] * a[j];
		sb0 += x[j] * b[j];
	}
	f64 ya = (sa0 + vec2d_get(a01, 1)) + vec2d_sum(a23);
	f64 yb = (sb0 + vec2d_get(b01, 1)) + vec2d_sum(b23);
	return ya + part * (yb - ya);
}

/* returns the sum of h[j] * m[j], j 0 to len - 1: the even j and the
   odd j in two partial sums, a term left over in the first */
DSPK_FN f64 dot_d(const f64 *h, const f64 *m, s32 len)
{
	vec2d y = vec2d_splat(0);
	s32 j = 0;
	for (; j + 2 <= len; j += 2)
		y = y + vec2d_load(h + j) * vec2d_load(m + j);
	f64 y0 = vec2d_get(y, 0);
	for (; j < len; j++)
		y0 += h[j] * m[j];
	return y0 + vec2d_get(y, 1);
}

/* out gets the sum of h[j] * m[j], j 0 to len - 1, h real and m
   complex (the partial sums of dot_d()) */
DSPK_FN void dot_cd(const f64 *h, const f64 *m, s32 len, f64 out[2])
{
	vec2d y0 = vec2d_splat(0), y1 = y0;
	s32 j = 0;
	for (; j + 2 <= len; j += 2) {
		y0 = y0 + vec2d_splat(h[j]) * vec2d_load(m + 2 * j);
		y1 = y1 + vec2d_splat(h[j + 1]) * vec2d_load(m + 2 * j + 2);
	}
	for (; j < len; j++)
		y0 = y0 + vec2d_splat(h[j]) * vec2d_load(m + 2 * j);
	vec2d_store(out, y0 + y1);
}

/* returns y0 plus the sum of h[j] * (m[mid - j] + m[mid + j]), j 1 to
   mid - 1 (the partial sums of dot_d(), y0 in the first) */
DSPK_FN f64 dot_d_sym(const f64 *h, const f64 *m, s32 mid, f64 y0)
{
	vec2d y = vec2d_make(y0, 0);
	s32 j = 1;
	for (; j + 2 <= mid; j += 2)
		y = y + vec2d_load(h + j) *
			(vec2d_make(m[mid - j], m[mid - j - 1]) +
			 vec2d_load(m + mid + j));
	f64 s = vec2d_get(y, 0);
	for (; j < mid; j++)
		s += h[j] * (m[mid - j] + m[mid + j]);
	return s + vec2d_get(y, 1);
}

/* the complex form of dot_d_sym(): y (complex) in, the sum out */
DSPK_FN void dot_cd_sym(const f64 *h, const f64 *m, s32 mid, f64 y[2])
{
	vec2d y0 = vec2d_load(y), y1 = vec2d_splat(0);
	s32 j = 1;
	for (; j + 2 <= mid; j += 2) {
		y0 = y0 + vec2d_splat(h[j]) *
			(vec2d_load(m + 2 * (mid - j)) +
			 vec2d_load(m + 2 * (mid + j)));
		y1 = y1 + vec2d_splat(h[j + 1]) *
			(vec2d_load(m + 2 * (mid - j - 1)) +
			 vec2d_load(m + 2 * (mid + j + 1)));
	}
	for (; j < mid; j++)
		y0 = y0 + vec2d_splat(h[j]) *
			(vec2d_load(m + 2 * (mid - j)) +
			 vec2d_load(m + 2 * (mid + j)));
	vec2d_store(y, y0 + y1);
}

/* the normal equations of a complex least squares fit (n unknowns):
   r (n x n complex, upper triangle) += conj(x) x^T and p += conj(x) t,
   x and t complex f32.  Each element on its own: conj(xi) * v = xr *
   (v.re, v.im) + xi * (-v.im, v.re), with xi = -x.im (a + (-b) is
   a - b, bit for bit) */
DSPK_FN void ls_rank1(f64 *r, f64 *p, const f32 *x, f32 tre, f32 tim, s32 n)
{
	vec2d xv[64], xs[64];
	for (s32 j = 0; j < n; j++) {
		const f64 re = x[2 * j], im = x[2 * j + 1];
		xv[j] = vec2d_make(re, im);
		xs[j] = vec2d_make(-im, re);
	}
	const vec2d tv = vec2d_make(tre, tim), ts = vec2d_make(-tim, tre);
	for (s32 i = 0; i < n; i++) {
		const vec2d xr = vec2d_splat(x[2 * i]);
		const vec2d xi = vec2d_splat(-static_cast<f64>(x[2 * i + 1]));
		f64 *row = r + 2 * i * n;
		for (s32 j = i; j < n; j++)
			vec2d_store(row + 2 * j, vec2d_load(row + 2 * j) +
				    (xr * xv[j] + xi * xs[j]));
		vec2d_store(p + 2 * i, vec2d_load(p + 2 * i) +
			    (xr * tv + xi * ts));
	}
}

} // namespace DSPK_NS
} // namespace dsp
