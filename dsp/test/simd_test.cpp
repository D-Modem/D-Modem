/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    simd_test.cpp - the forms of simd.h against plain code on the FPU.
 *    CMake compiles this file once for each form (DMODEM_SIMD_SCALAR,
 *    DMODEM_SIMD_INTRIN or neither) and SIMD_SUITE names the form.  Each
 *    test compares the results bit for bit: a loop with vec4 or vec2d
 *    must give the same values as the same loop on plain values in the
 *    same order.  Thus each form gives the same values as each other
 *    form.
 *
 *    (The GoertzelBank sizes here are not the sizes that the library
 *    uses, thus the library's copies of the template are not these.)
 */

#include <gtest/gtest.h>

#include <string.h>

#include <complex>

#include "cplx_vec.h"
#include "dsp.h"
#include "simd.h"

#ifndef SIMD_SUITE
#define SIMD_SUITE Simd
#endif

using namespace dsp;

/* returns a uniform value in -1 .. 1 (a fixed sequence) */
static f32 uniform(unsigned *st)
{
	*st = *st * 1103515245u + 12345u;
	return static_cast<f32>((*st >> 8) / 8388608.0 - 1);
}

/* returns true if a and b have the same bits */
static bool same(f32 a, f32 b)
{
	return memcmp(&a, &b, sizeof(a)) == 0;
}

/* returns true if a and b have the same bits */
static bool same(f64 a, f64 b)
{
	return memcmp(&a, &b, sizeof(a)) == 0;
}

/* the form under test, in the test's log */
TEST(SIMD_SUITE, Form)
{
	printf("simd.h form: %s\n", DMODEM_SIMD_FORM);
#if defined(DMODEM_SIMD_SCALAR)
	EXPECT_STREQ(DMODEM_SIMD_FORM, "scalar");
#elif defined(DMODEM_SIMD_INTRIN)
	EXPECT_STREQ(DMODEM_SIMD_FORM, "intrin");
#endif
}

/* each element of +, - and * on its own, and the loads and shuffles */
TEST(SIMD_SUITE, Vec4Elements)
{
	unsigned st = 7;
	f32 a[8], b[8], out[4];
	for (int t = 0; t < 1000; t++) {
		for (int i = 0; i < 8; i++) {
			a[i] = uniform(&st) * 1000;
			b[i] = uniform(&st);
		}
		const vec4 va = vec4_load(a), vb = vec4_load(b);
		vec4_store(out, va * vb - vb + va);
		for (int i = 0; i < 4; i++)
			ASSERT_TRUE(same(out[i], a[i] * b[i] - b[i] + a[i]));
		vec4_store(out, vec4_load_rev(a + 3));
		for (int i = 0; i < 4; i++)
			ASSERT_TRUE(same(out[i], a[3 - i]));
		vec4 ev, od;
		vec4_load2(a, &ev, &od);
		for (int i = 0; i < 4; i++) {
			ASSERT_TRUE(same(vec4_get(ev, i), a[2 * i]));
			ASSERT_TRUE(same(vec4_get(od, i), a[2 * i + 1]));
		}
		vec4_store(out, vec4_swap2(va));
		ASSERT_TRUE(same(out[0], a[1]) && same(out[1], a[0]) &&
			    same(out[2], a[3]) && same(out[3], a[2]));
		ASSERT_TRUE(same(vec4_sum(va), (a[0] + a[1]) + (a[2] + a[3])));
		ASSERT_TRUE(same(vec4_get(vec4_splat(a[5]), 2), a[5]));
	}
}

/* each element of +, - and * on its own, and the sum */
TEST(SIMD_SUITE, Vec2dElements)
{
	unsigned st = 11;
	for (int t = 0; t < 1000; t++) {
		f64 a[2], b[2];
		for (int i = 0; i < 2; i++) {
			a[i] = uniform(&st) * 1e6 + uniform(&st);
			b[i] = uniform(&st) / 3.0;
		}
		const vec2d v = vec2d_load(a) * vec2d_load(b) -
			vec2d_make(b[0], b[1]) + vec2d_splat(a[1]);
		for (int i = 0; i < 2; i++)
			ASSERT_TRUE(same(vec2d_get(v, i),
					 a[i] * b[i] - b[i] + a[1]));
		ASSERT_TRUE(same(vec2d_sum(vec2d_load(a)), a[0] + a[1]));
	}
}

/* cplx_dot(), cplx_pow_sum() and cplx_lms() (cplx_vec.h) against their
   sums on plain values: partial sum i % 4, (s0 + s1) + (s2 + s3), then
   the rest */
TEST(SIMD_SUITE, ComplexSums)
{
	unsigned st = 3;
	for (s32 n = 1; n <= 37; n++) {
		cplx a[37], b[37], w[37], w2[37];
		for (s32 i = 0; i < n; i++) {
			a[i] = cplx_make(uniform(&st), uniform(&st));
			b[i] = cplx_make(uniform(&st), uniform(&st));
			w[i] = w2[i] = cplx_make(uniform(&st), uniform(&st));
		}
		f32 sr[4] = {}, si[4] = {}, sp[4] = {};
		s32 i = 0;
		for (; i < n / 4 * 4; i++) {
			sr[i % 4] += a[i].re * b[i].re - a[i].im * b[i].im;
			si[i % 4] += a[i].re * b[i].im + a[i].im * b[i].re;
		}
		cplx want = cplx_make((sr[0] + sr[1]) + (sr[2] + sr[3]),
				      (si[0] + si[1]) + (si[2] + si[3]));
		for (; i < n; i++)
			want = cplx_add(want, cplx_mul(a[i], b[i]));
		const cplx got = cplx_dot(a, b, n);
		ASSERT_TRUE(same(got.re, want.re) && same(got.im, want.im))
			<< "n " << n;

		/* the power: two values (four floats) at a time */
		for (i = 0; i + 2 <= n; i += 2) {
			sp[0] += a[i].re * a[i].re;
			sp[1] += a[i].im * a[i].im;
			sp[2] += a[i + 1].re * a[i + 1].re;
			sp[3] += a[i + 1].im * a[i + 1].im;
		}
		f32 pw = (sp[0] + sp[1]) + (sp[2] + sp[3]);
		for (; i < n; i++)
			pw += cplx_pow(a[i]);
		ASSERT_TRUE(same(cplx_pow_sum(a, n), pw)) << "n " << n;

		/* the LMS step, each element on its own */
		const cplx e = cplx_make(0.25f, -0.125f);
		cplx_lms(w, b, e, 0.01f, n);
		for (i = 0; i < n; i++) {
			const cplx g = cplx_mulc(e, b[i]);
			w2[i].re += 0.01f * g.re;
			w2[i].im += 0.01f * g.im;
			ASSERT_TRUE(same(w[i].re, w2[i].re) &&
				    same(w[i].im, w2[i].im)) << "n " << n;
		}
	}
}

/* a bank of N filters against N Goertzel filters of their own, over
   several blocks (the block ends, the powers and the restart) */
template <int N>
static void bank_matches_filters()
{
	static const f32 freqs[9] = { 300, 980, 1100, 1300, 1650,
				      1850, 2100, 2225, 3000 };
	const s16 len = 160;
	GoertzelBank<N> bank;
	Goertzel one[N];
	bank.init(freqs, len, 8000);
	for (int k = 0; k < N; k++)
		one[k].init(freqs[k], len, 8000);
	unsigned st = 5;
	for (int i = 0; i < 5 * len + 17; i++) {
		const f32 x = uniform(&st) * 8000 +
			3000 * dsp_sinf(static_cast<f32>(i) * 0.9f);
		s16 done = bank.run(x);
		for (int k = 0; k < N; k++) {
			ASSERT_EQ(one[k].run(x), done);
			ASSERT_TRUE(same(bank.power[k], one[k].power))
				<< "filter " << k << " sample " << i;
			ASSERT_TRUE(same(bank.s1[k], one[k].s1));
			ASSERT_TRUE(same(bank.s2[k], one[k].s2));
		}
	}
}

/* bit for bit as single filters: a bank that fills its last vector
   (8) and two that do not (5, 9) */
TEST(SIMD_SUITE, GoertzelBankMatchesFilters)
{
	bank_matches_filters<5>();
	bank_matches_filters<8>();
	bank_matches_filters<9>();
}
