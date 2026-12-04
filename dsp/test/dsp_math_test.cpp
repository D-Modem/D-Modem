/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dsp_math_test.cpp - the table-driven math of dsp_util.cpp against
 *    the C library: dsp_atan2() over all octants and the special zeros,
 *    and the oscillator's sine and cosine over many cycles; the Viterbi
 *    decoder of the 4D trellis code against a plain decoder
 */

#include <gtest/gtest.h>

#include <math.h>
#include <stdlib.h>

#include "dsp.h"
#include "v34.h"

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

/* a plain Viterbi decoder of the 4D trellis code: each state and each
   input in turn, from v34_trellis_next(); a state keeps the first
   strictly smallest way in */
struct PlainViterbi {
	enum { TB = V34_TB };
	float metric[64];
	unsigned char prev[TB][64];
	s32 pa[TB][64], pb[TB][64];
	int t = 0, n = 0;

	/* the paths cleared: a path from each state */
	void init()
	{
		for (float &m : metric)
			m = 0;
	}

	/* a 4D symbol (the arguments of Viterbi4d::step()); returns 1
	   with out the symbol TB - 1 back, 0 while the paths fill */
	int step(int states, int v0, const float *da, const s32 *ca,
		 const float *db, const s32 *cb, s32 *out)
	{
		const int ny = states == 16 ? 4 : 16;
		float m2[64];
		for (int s = 0; s < states; s++)
			m2[s] = 1e30f;
		for (int s = 0; s < states; s++)
			for (int y = 0; y < ny; y++)
				for (int l0 = 0; l0 < 8; l0++)
					for (int l1 = 0; l1 < 8; l1++) {
						if ((v34_conv_in(static_cast<s16>(l0),
								 static_cast<s16>(l1)) &
						     (ny - 1)) != y ||
						    ((l0 ^ l1) & 1) != ((s ^ v0) & 1))
							continue;
						const int ns = v34_trellis_next(
							static_cast<s16>(states),
							static_cast<s16>(s),
							static_cast<s16>(y));
						const float m = metric[s] +
								(da[l0] + db[l1]);
						if (m < m2[ns]) {
							m2[ns] = m;
							prev[t][ns] = static_cast<
								unsigned char>(s);
							pa[t][ns] = ca[l0];
							pb[t][ns] = cb[l1];
						}
					}
		int bs = 0;
		for (int s = 1; s < states; s++)
			if (m2[s] < m2[bs])
				bs = s;
		const float best = m2[bs];
		for (int s = 0; s < states; s++)
			metric[s] = m2[s] - best;
		int tt = t;
		t = (t + 1) % TB;
		if (++n < TB)
			return 0;
		int s = bs;
		for (int k = 0; k < TB - 1; k++) {
			s = prev[tt][s];
			tt = (tt + TB - 1) % TB;
		}
		out[0] = pa[tt][s];
		out[1] = pb[tt][s];
		return 1;
	}
};

/* Viterbi4d::step() gives the symbols of the plain decoder: the 16, 32
   and 64 state codes, 3000 4D symbols of random metrics each, with and
   without the inversion of Y0 */
TEST(DspMath, Viterbi4dMatchesAPlainDecoder)
{
	for (int states = 16; states <= 64; states *= 2) {
		Viterbi4d<V34_TB> *vit = new Viterbi4d<V34_TB>;
		PlainViterbi *ref = new PlainViterbi;
		unsigned st = static_cast<unsigned>(states);
		int outs = 0;
		vit->init(-1);
		ref->init();
		for (int i = 0; i < 3000; i++) {
			float da[8], db[8];
			s32 ca[8], cb[8], o1[2] = {}, o2[2] = {};
			for (int l = 0; l < 8; l++) {
				da[l] = static_cast<float>(uniform(&st) + 1);
				db[l] = static_cast<float>(uniform(&st) + 1);
				ca[l] = i * 16 + l;
				cb[l] = i * 16 + 8 + l;
			}
			const int v0 = (i / 7) & 1;
			const int g1 = vit->step(static_cast<s16>(states),
						 static_cast<s16>(v0), da, ca,
						 db, cb, o1);
			const int g2 = ref->step(states, v0, da, ca, db, cb,
						 o2);
			ASSERT_EQ(g1, g2) << states << " states, symbol " << i;
			if (g1) {
				ASSERT_EQ(o1[0], o2[0])
					<< states << " states, symbol " << i;
				ASSERT_EQ(o1[1], o2[1])
					<< states << " states, symbol " << i;
				outs++;
			}
		}
		EXPECT_EQ(outs, 3000 - V34_TB + 1) << states << " states";
		delete vit;
		delete ref;
	}
}
