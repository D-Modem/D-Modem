/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    kernels_test.cpp - the sets of instructions of dsp_kernels.h
 *    against the base set.  In a build with more than one set
 *    (DMODEM_KERNEL_DISPATCH), each set that the CPU has must give the
 *    results of the base set: bit for bit where the FPU calculates in
 *    the type of its operands, and within a small error where the base
 *    set uses the x87 (its wider registers).  In a build with one set,
 *    the tests show the set and stop.
 */

#include <gtest/gtest.h>

#include <cfloat>
#include <math.h>
#include <string.h>

#include <vector>

#include "dsp_kernels.h"

using namespace dsp;

#ifdef DMODEM_KERNEL_DISPATCH

/* the names of all the sets, the base set first */
static const char *const NAMES[] = { "base", "sse", "sse2", "altivec",
					   "neon" };

/* returns a uniform value in -1 .. 1 (a fixed sequence) */
static f32 uniform(unsigned *st)
{
	*st = *st * 1103515245u + 12345u;
	return static_cast<f32>((*st >> 8) / 8388608.0 - 1);
}

/* true when the base set calculates in wider registers (x87) */
static bool wide()
{
#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD != 0
	return true;
#else
	return false;
#endif
}

/* expects got to be want: the same bits, or (the base set wide) within
   a small error of the size of mag and of want */
static void near(f64 got, f64 want, f64 mag, const char *what,
		 const char *set)
{
	if (wide()) {
		EXPECT_LE(fabs(got - want),
			  1e-4 * (fabs(mag) + fabs(want) + 1))
			<< what << " in " << set;
	} else {
		EXPECT_EQ(memcmp(&got, &want, sizeof(got)), 0)
			<< what << " in " << set << ": " << got << " for "
			<< want;
	}
}

/* the data of one round: arrays of f32 and of f64 with room before and
   after the part that the loops read */
struct Data {
	enum { N = 256, PAD = 64 };
	std::vector<f32> a, b, c, w;
	std::vector<f64> x, y, z, r, p;

	/* fills the arrays with random values from the seed */
	explicit Data(unsigned seed)
	{
		unsigned st = seed;
		for (auto *v : { &a, &b, &c, &w }) {
			v->resize(N + 2 * PAD);
			for (auto &e : *v)
				e = uniform(&st) * 100;
		}
		for (auto *v : { &x, &y, &z }) {
			v->resize(2 * N + 2 * PAD);
			for (auto &e : *v)
				e = uniform(&st) * 10.0 + uniform(&st) * 1e-6;
		}
		r.assign(2 * 64 * 64, 0.5);
		p.assign(2 * 64, 0.25);
	}
	/* the start of the part of a that the loops read */
	f32 *fa() { return a.data() + PAD; }
	/* the start of the part of b that the loops read */
	f32 *fb() { return b.data() + PAD; }
	/* the start of the part of c that the loops read */
	f32 *fc() { return c.data() + PAD; }
	/* the start of the part of w that the loops read */
	f32 *fw() { return w.data() + PAD; }
	/* the start of the part of x that the loops read */
	f64 *dx() { return x.data() + PAD; }
	/* the start of the part of y that the loops read */
	f64 *dy() { return y.data() + PAD; }
	/* the start of the part of z that the loops read */
	f64 *dz() { return z.data() + PAD; }
};

/* each loop of set k against the same loop of the base set b, over
   lengths and data */
static void compare(const DspKernels &k, const DspKernels &b)
{
	const char *s = k.name;
	for (unsigned seed = 1; seed <= 5; seed++)
	for (s32 n = 4; n <= 64; n += 12) {
		Data d1(seed), d2(seed);
		f32 o1[3], o2[3];
		f64 e1[2], e2[2];

		near(k.dot(d1.fa(), d1.fb(), n), b.dot(d2.fa(), d2.fb(), n),
		     n * 1e4, "dot", s);
		k.dot2(d1.fa(), d1.fc(), d1.fb(), n, o1);
		b.dot2(d2.fa(), d2.fc(), d2.fb(), n, o2);
		near(o1[0], o2[0], n * 1e4, "dot2", s);
		near(o1[1], o2[1], n * 1e4, "dot2", s);
		near(k.dot_rev(d1.fa(), d1.fb() + n, n),
		     b.dot_rev(d2.fa(), d2.fb() + n, n), n * 1e4, "dot_rev", s);
		near(k.pow_rev(d1.fb() + n, n), b.pow_rev(d2.fb() + n, n),
		     n * 1e4, "pow_rev", s);
		k.axpy_rev(d1.fw(), 0.01f, d1.fb() + n, n);
		b.axpy_rev(d2.fw(), 0.01f, d2.fb() + n, n);
		near(k.axpy_slope_rev(d1.fw(), 0.02f, true, d1.fb() + n, n),
		     b.axpy_slope_rev(d2.fw(), 0.02f, true, d2.fb() + n, n),
		     n * 1e4, "axpy_slope_rev", s);
		k.dot_split(d1.fa(), d1.fb(), d1.fc(), n, o1);
		b.dot_split(d2.fa(), d2.fb(), d2.fc(), n, o2);
		near(o1[0], o2[0], n * 1e4, "dot_split", s);
		near(o1[1], o2[1], n * 1e4, "dot_split", s);
		k.lerp_dot_split(d1.fa(), d1.fw(), 0.3f, d1.fb(), d1.fc(), n, o1);
		b.lerp_dot_split(d2.fa(), d2.fw(), 0.3f, d2.fb(), d2.fc(), n, o2);
		near(o1[0], o2[0], n * 1e4, "lerp_dot_split", s);
		near(o1[1], o2[1], n * 1e4, "lerp_dot_split", s);
		near(k.lerp_dot(d1.fa(), d1.fw(), 0.7f, d1.fb(), n),
		     b.lerp_dot(d2.fa(), d2.fw(), 0.7f, d2.fb(), n), n * 1e4,
		     "lerp_dot", s);

		/* the complex loops take any n: n - 1 too */
		for (s32 m = n - 1; m <= n; m++) {
			k.cdot(d1.fa(), d1.fb(), m, o1);
			b.cdot(d2.fa(), d2.fb(), m, o2);
			near(o1[0], o2[0], m * 1e4, "cdot", s);
			near(o1[1], o2[1], m * 1e4, "cdot", s);
			k.cdot_diff(d1.fa(), d1.fb() + 2, m, o1);
			b.cdot_diff(d2.fa(), d2.fb() + 2, m, o2);
			near(o1[0], o2[0], m * 1e4, "cdot_diff", s);
			near(o1[1], o2[1], m * 1e4, "cdot_diff", s);
			near(k.cpow_sum(d1.fa(), m), b.cpow_sum(d2.fa(), m),
			     m * 1e4, "cpow_sum", s);
			k.clms(d1.fw(), d1.fb(), 0.5f, -0.25f, 0.01f, m);
			b.clms(d2.fw(), d2.fb(), 0.5f, -0.25f, 0.01f, m);
		}
		for (s32 i = 0; i < 2 * n; i++)
			near(d1.fw()[i], d2.fw()[i], 100, "clms, axpy_rev", s);

		/* the Goertzel filters: coefficients below 2 */
		for (s32 i = 0; i < n; i++)
			d1.fc()[i] = d2.fc()[i] = 1.9f * d1.fc()[i] / 100;
		for (s32 t = 0; t < 40; t++) {
			k.goertzel(d1.fc(), d1.fa(), d1.fb(), n, d1.fw()[t]);
			b.goertzel(d2.fc(), d2.fa(), d2.fb(), n, d2.fw()[t]);
		}
		for (s32 i = 0; i < n; i++)
			near(d1.fa()[i], d2.fa()[i], 1e6, "goertzel", s);

		k.dot_pow(d1.fw(), d1.fb(), n, o1);
		b.dot_pow(d2.fw(), d2.fb(), n, o2);
		near(o1[0], o2[0], n * 1e4, "dot_pow", s);
		near(o1[1], o2[1], n * 1e4, "dot_pow", s);
		near(k.dot_even(d1.fw(), d1.fb(), n / 2 / 4 * 4),
		     b.dot_even(d2.fw(), d2.fb(), n / 2 / 4 * 4), n * 1e4,
		     "dot_even", s);
		k.dot2_pow(d1.fw(), d1.fb(), d1.fc(), n, o1);
		b.dot2_pow(d2.fw(), d2.fb(), d2.fc(), n, o2);
		for (s32 i = 0; i < 3; i++)
			near(o1[i], o2[i], n * 1e4, "dot2_pow", s);
		k.axpy(d1.fw(), 0.03f, d1.fb(), n);
		b.axpy(d2.fw(), 0.03f, d2.fb(), n);
		k.axpy_rot(d1.fw(), 0.03f, 0.8f, 0.6f, d1.fb(), d1.fc(), n);
		b.axpy_rot(d2.fw(), 0.03f, 0.8f, 0.6f, d2.fb(), d2.fc(), n);
		for (s32 i = 0; i < n; i++)
			near(d1.fw()[i], d2.fw()[i], 100, "axpy, axpy_rot", s);

		/* f64, any n */
		for (s32 m = n - 1; m <= n; m++) {
			near(k.lerp_dot_d(d1.dx(), d1.dy(), d1.dz(), m, 0.4),
			     b.lerp_dot_d(d2.dx(), d2.dy(), d2.dz(), m, 0.4),
			     m * 100, "lerp_dot_d", s);
			near(k.dot_d(d1.dx(), d1.dy(), m),
			     b.dot_d(d2.dx(), d2.dy(), m), m * 100, "dot_d", s);
			k.dot_cd(d1.dx(), d1.dy(), m, e1);
			b.dot_cd(d2.dx(), d2.dy(), m, e2);
			near(e1[0], e2[0], m * 100, "dot_cd", s);
			near(e1[1], e2[1], m * 100, "dot_cd", s);
			near(k.dot_d_sym(d1.dx(), d1.dy(), m / 2, 1.5),
			     b.dot_d_sym(d2.dx(), d2.dy(), m / 2, 1.5), m * 100,
			     "dot_d_sym", s);
			e1[0] = e2[0] = 0.5;
			e1[1] = e2[1] = -0.5;
			k.dot_cd_sym(d1.dx(), d1.dy(), m / 2, e1);
			b.dot_cd_sym(d2.dx(), d2.dy(), m / 2, e2);
			near(e1[0], e2[0], m * 100, "dot_cd_sym", s);
			near(e1[1], e2[1], m * 100, "dot_cd_sym", s);
		}
		k.ls_rank1(d1.r.data(), d1.p.data(), d1.fa(), 0.5f, 0.25f, n);
		b.ls_rank1(d2.r.data(), d2.p.data(), d2.fa(), 0.5f, 0.25f, n);
		for (size_t i = 0; i < d1.r.size(); i++)
			near(d1.r[i], d2.r[i], 1e4, "ls_rank1", s);
		for (size_t i = 0; i < d1.p.size(); i++)
			near(d1.p[i], d2.p[i], 1e4, "ls_rank1", s);
	}
}

/* each set that the CPU has against the base set */
TEST(Kernels, EachSetMatchesTheBase)
{
	const DspKernels *base = dsp_kernels_find("base");
	ASSERT_NE(base, nullptr);
	const DspKernels *was = dsp_kernels_active;
	s32 tested = 0;
	for (const char *name : NAMES) {
		const DspKernels *k = dsp_kernels_find(name);
		if (!k || dsp_kernels_select(name))
			continue;
		printf("set %s\n", name);
		compare(*k, *base);
		tested++;
	}
	dsp_kernels_active = was;
	EXPECT_GE(tested, 1);
}

/* the start selects the best set that the CPU has (DMODEM_SIMD not
   set), and DMODEM_SIMD's names select only sets of the build */
TEST(Kernels, Selection)
{
	printf("set in use: %s\n", dsp_kernels_name());
	const DspKernels *was = dsp_kernels_active;
	EXPECT_EQ(dsp_kernels_select("base"), 0);
	EXPECT_STREQ(dsp_kernels_name(), "base");
	EXPECT_EQ(dsp_kernels_select("no-such-set"), -1);
	EXPECT_STREQ(dsp_kernels_name(), "base");
	dsp_kernels_active = was;
}

#else

/* one set: the tests here have nothing to compare */
TEST(Kernels, OneSet)
{
	printf("one set: %s\n", dsp_kernels_name());
	GTEST_SKIP() << "the build has one set of instructions";
}

#endif
