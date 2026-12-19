/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v92a_su_test.cpp - the V.92 analogue modem's PCM upstream against
 *    a digital modem other than ours (issue 265, libv90modem):
 *
 *    - the transmitter (V92ATx) in phase 3: a digital modem must find
 *      each reversal of Su in a short window, also the second one, which
 *      comes half a symbol from the instants of the codec
 *      (9.5.2.1.7/V.92).  A digital modem that did not find it in time
 *      started its training 24 symbols late and did not receive CPt;
 *    - TRN2u's two bits in a symbol: the magnitude (LSB) first, as the
 *      modems of other companies send them;
 *    - a CPd with sections of 128 taps, the Lmax that our INFO1a gives.
 */

#include <math.h>

#include <vector>

#include <gtest/gtest.h>

#include "bits.h"
#include "v92.h"
#include "v92a.h"

using namespace dsp;

namespace {

/* a reversal detector in a 6-sample window, as a digital modem can
   have it: armed after 12 samples of a signal that repeats each 6
   samples and is its own inverse 3 samples on; then a reversal is a
   window of 6 samples where x(n) is near -x(n - 6) */
struct RevDet {
	std::vector<f64> x;
	int run = 0;
	bool armed = false;

	/* sum of x(n) x(n - lag) and of the two powers over w samples
	   to the sample n */
	void sums(size_t n, int lag, int w, f64 *c, f64 *e) const
	{
		*c = *e = 0;
		for (int i = 0; i < w; i++) {
			f64 a = x[n - i], b = x[n - i - lag];
			*c += 2 * a * b;
			*e += a * a + b * b;
		}
	}

	/* the next sample: true on a reversal */
	bool tick(f64 v)
	{
		f64 c48, e48, a48, e3, c6, e6;
		size_t n;

		x.push_back(v);
		n = x.size() - 1;
		if (n < 60)
			return false;
		sums(n, 6, 48, &c48, &e48);
		sums(n, 3, 48, &a48, &e3);
		sums(n, 6, 6, &c6, &e6);
		if (e48 > 1e4 && c48 > 0.75 * e48 && -a48 > 0.75 * e3)
			run++;
		else
			run = 0;
		if (run >= 12)
			armed = true;
		if (!armed)
			return false;
		if (e6 > 1e3 && c6 < -0.5 * e6) {
			armed = false;
			run = 0;
			return true;
		}
		if (run == 0 && c48 < 0.25 * e48)
			armed = false;
		return false;
	}
};

/* Su, Su-bar of 24.5 T, Su until the Jp of a digital modem that asks
   for frac, Su-bar of 24 T and frac, then TRN1u, on an 8000 Hz line at
   the codec's instants: the samples where the detector finds a
   reversal, and the times of the second Su-bar and of TRN1u */
void run_su(f64 frac, std::vector<long> *revs, f64 *subar2,
	    f64 *trn1)
{
	static V92ATx tx;
	RevDet det;
	long k;
	bool sub1 = false;

	tx.init(8000, 3000);
	tx.segment(V92A_SU);
	*subar2 = *trn1 = -1;
	for (k = 0; k < 2000; k++) {
		if (k == 600) {
			tx.jp_frac = frac;
			tx.jp_req = 1;
		}
		f64 y = tx.sample();
		if (tx.seg == V92A_SUBAR && !tx.second)
			sub1 = true;
		if (sub1 && tx.second && tx.seg == V92A_SUBAR && *subar2 < 0)
			*subar2 = tx.tnext;
		if (tx.seg == V92A_TRN1 && *trn1 < 0)
			*trn1 = tx.tnext;
		if (det.tick(y))
			revs->push_back(k);
	}
}

} // namespace

/* the two reversals of Su are found, the second in the Su-bar of 24 T
   after Jp: before TRN1u starts, whatever the fraction of Jp */
TEST(V92ASu, ReversalsAreFoundInTime)
{
	static const f64 fracs[] = { 0.5, 0.0, 0.25, 0.75 };

	for (f64 frac : fracs) {
		std::vector<long> revs;
		f64 subar2, trn1;

		run_su(frac, &revs, &subar2, &trn1);
		ASSERT_GT(subar2, 0) << "frac " << frac;
		ASSERT_GT(trn1, subar2) << "frac " << frac;
		ASSERT_EQ(revs.size(), 2u) << "frac " << frac;
		/* the second: in the 24 T of Su-bar, not at TRN1u */
		EXPECT_GE(revs[1], subar2) << "frac " << frac;
		EXPECT_LE(revs[1] + 8, trn1) << "frac " << frac;
	}
}

/* TRN2u on an 8000 Hz line at the codec's instants (each sample is one
   symbol): read with the magnitude bit first and the sign bit second,
   it descrambles to ones */
TEST(V92ASu, Trn2uHasTheMagnitudeBitFirst)
{
	static V92ATx tx;
	const f32 lu = 3000;
	u32 reg = 0;
	s16 last = 0, ones = 0, k;

	tx.init(8000, lu);
	tx.segment(V92A_TRN2);
	for (k = 0; k < 400; k++) {
		f32 y = tx.sample();
		s16 s = y < 0, m = fabsf(y) > 0.894f * lu;
		s16 b0 = descramble(&reg, SCR_GPA, m);
		s16 b1 = descramble(&reg, SCR_GPA, s ^ last);
		last = s;
		/* (after the descrambler's 23 bits) */
		if (k >= 12)
			ones += b0 && b1;
	}
	EXPECT_EQ(ones, 400 - 12);
}

/* a CPd with a prefilter of 128 taps (as libv90modem sends it) and a
   precoder of 64: its length is found, and it parses with every tap */
TEST(V92ASu, CpdWith128TapsParses)
{
	static V92Cpd c, d;
	static unsigned char b[8192];
	s16 i, j, n;

	c.drn = 16;
	c.g = 0.5;
	for (i = 0; i < 12; i++)
		c.M[i] = 54;
	c.len[1] = 64;
	c.len[2] = 128;
	for (i = 1; i < 3; i++)
		for (j = 0; j < c.len[i]; j++)
			c.coef[i][j] = static_cast<s16>(j * 37 - 1000 * i);
	c.ncon = 1;
	c.lc[0] = 56;
	for (j = 0; j < c.lc[0]; j++)
		c.pts[0][j] = 15 + 500 * j;
	n = c.build(b, 12);
	ASSERT_GT(n, 0);
	s32 len = v92_cpd_length(b, n);
	ASSERT_GT(len, 0);
	ASSERT_LE(len, n);
	ASSERT_EQ(d.parse(b, static_cast<s16>(len)), 0);
	EXPECT_EQ(d.len[1], 64);
	EXPECT_EQ(d.len[2], 128);
	for (j = 0; j < 128; j++)
		EXPECT_EQ(d.coef[2][j], c.coef[2][j]) << "tap " << j;
	EXPECT_EQ(d.lc[0], 56);
}

namespace {

/* a CPd that the analogue modem can take: drn 19 (K = 72), one
   constellation of 128 positive points, M = 64 on every symbol */
V92Cpd cpd_good()
{
	V92Cpd c{};
	c.drn = 19;
	c.trellis = 0;
	c.g = 1;
	c.ncon = 1;
	c.lc[0] = 128;
	for (s16 i = 0; i < 12; i++)
		c.M[i] = 64;
	for (s16 j = 0; j < c.lc[0]; j++)
		c.pts[0][j] = 15 + 60 * j;
	return c;
}

} // namespace

/* a far end's CPd with fields out of range (Table 30/V.92) is
   refused before V92ATx uses it: drn above 19 makes K larger than
   the frame buffer, trellis 3 has no code, a constellation index past
   ncon reads past pts[], and M above LC on a trellis frame's 4th
   symbol gives a class with no point */
TEST(V92ACpd, Bounds)
{
	V92Cpd c = cpd_good();
	EXPECT_EQ(v92a_cpd_ok(c), 1);

	c = cpd_good();
	c.drn = 20;
	EXPECT_EQ(v92a_cpd_ok(c), 0);
	c.drn = 30;
	c.M[0] = 255;
	EXPECT_EQ(v92a_cpd_ok(c), 0);

	c = cpd_good();
	c.trellis = 3;
	EXPECT_EQ(v92a_cpd_ok(c), 0);

	c = cpd_good();
	c.con[2] = 1;
	EXPECT_EQ(v92a_cpd_ok(c), 0);

	c = cpd_good();
	c.g = 0;
	EXPECT_EQ(v92a_cpd_ok(c), 0);

	/* 2 LC on symbols other than 3, 7 and 11; LC at most on those */
	for (s16 i = 0; i < 12; i++) {
		c = cpd_good();
		c.M[i] = 129;
		EXPECT_EQ(v92a_cpd_ok(c), i % 4 != 3) << "symbol " << i;
		c.M[i] = 257;
		EXPECT_EQ(v92a_cpd_ok(c), 0) << "symbol " << i;
	}
}
