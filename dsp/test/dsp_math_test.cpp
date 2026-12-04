/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dsp_math_test.cpp - the table-driven math of dsp_util.cpp against
 *    the C library: dsp_atan2() over all octants and the special zeros,
 *    and the oscillator's sine and cosine over many cycles
 */

#include <gtest/gtest.h>

#include <math.h>
#include <stdlib.h>

#include "dsp.h"

using namespace dsp;

/* returns a uniform value in -1 .. 1 (a fixed sequence) */
static double uniform(unsigned *st)
{
	*st = *st * 1103515245u + 12345u;
	return (*st >> 8) / 8388608.0 - 1;
}

/* dsp_atan2() within 1e-15 of atan2() at 200000 points, also near
   the axes */
TEST(DspMath, Atan2MatchesTheCLibrary)
{
	unsigned st = 1;
	double worst = 0;
	for (int i = 0; i < 200000; i++) {
		double y = uniform(&st) * 1000, x = uniform(&st) * 1000;
		if (i % 7 == 0)
			y *= 1e-6;      /* near the axes */
		if (i % 11 == 0)
			x *= 1e-6;
		double e = fabs(dsp_atan2(y, x) - atan2(y, x));
		if (e > worst)
			worst = e;
	}
	EXPECT_LT(worst, 1e-15);
}

/* dsp_atan2() on the axes, on the diagonals and at the signed zeros */
TEST(DspMath, Atan2AxesAndZeros)
{
	EXPECT_EQ(dsp_atan2(0.0, 1.0), 0.0);
	EXPECT_DOUBLE_EQ(dsp_atan2(1.0, 0.0), M_PI / 2);
	EXPECT_DOUBLE_EQ(dsp_atan2(-1.0, 0.0), -M_PI / 2);
	EXPECT_DOUBLE_EQ(dsp_atan2(0.0, -1.0), M_PI);
	EXPECT_DOUBLE_EQ(dsp_atan2(-0.0, -1.0), -M_PI);
	EXPECT_DOUBLE_EQ(dsp_atan2(1.0, 1.0), M_PI / 4);
	EXPECT_DOUBLE_EQ(dsp_atan2(-1.0, -1.0), -3 * M_PI / 4);
	EXPECT_EQ(dsp_atan2(0.0, 0.0), 0.0);
	EXPECT_DOUBLE_EQ(dsp_atan2(0.0, -0.0), M_PI);
	EXPECT_TRUE(signbit(dsp_atan2(-0.0, 0.0)));
}

/* the oscillator's cosine and sine within a float's step of cos() and
   sin() over 100000 samples */
TEST(DspMath, OscillatorMatchesTheCLibrary)
{
	Osc o;
	double ph = 0, worst = 0;
	o.phase = 0;
	o.set_freq(1234.5f, 8000);
	for (int i = 0; i < 100000; i++) {
		cplx v = o.next_cplx();
		double ec = fabs(v.re - cos(2 * M_PI * ph)),
		       es = fabs(v.im - sin(2 * M_PI * ph));
		if (ec > worst)
			worst = ec;
		if (es > worst)
			worst = es;
		ph += o.inc;
		ph -= floor(ph);
	}
	/* a float's step near 1, and the phase's own rounding */
	EXPECT_LT(worst, 2e-7);
}
