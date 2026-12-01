/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v92a_su_test.cpp - the PCM upstream transmitter of the analogue
 *    modem (V92ATx) in phase 3: a digital modem must find each reversal
 *    of Su in a short window, also the second one, which comes half a
 *    symbol from the instants of the codec (9.5.2.1.7/V.92).  A digital
 *    modem that did not find it in time started its training 24 symbols
 *    late and did not receive CPt (issue 265)
 */

#include <math.h>

#include <vector>

#include <gtest/gtest.h>

#include "v92a.h"

using namespace dsp;

namespace {

/* a reversal detector in a 6-sample window, as a digital modem can
   have it: armed after 12 samples of a signal that repeats each 6
   samples and is its own inverse 3 samples on; then a reversal is a
   window of 6 samples where x(n) is near -x(n - 6) */
struct RevDet {
	std::vector<double> x;
	int run = 0;
	bool armed = false;

	/* sum of x(n) x(n - lag) and of the two powers over w samples
	   to the sample n */
	void sums(size_t n, int lag, int w, double *c, double *e) const
	{
		*c = *e = 0;
		for (int i = 0; i < w; i++) {
			double a = x[n - i], b = x[n - i - lag];
			*c += 2 * a * b;
			*e += a * a + b * b;
		}
	}

	/* the next sample: true on a reversal */
	bool tick(double v)
	{
		double c48, e48, a48, e3, c6, e6;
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
void run_su(double frac, std::vector<long> *revs, double *subar2,
	    double *trn1)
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
		double y = tx.sample();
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
	static const double fracs[] = { 0.5, 0.0, 0.25, 0.75 };

	for (double frac : fracs) {
		std::vector<long> revs;
		double subar2, trn1;

		run_su(frac, &revs, &subar2, &trn1);
		ASSERT_GT(subar2, 0) << "frac " << frac;
		ASSERT_GT(trn1, subar2) << "frac " << frac;
		ASSERT_EQ(revs.size(), 2u) << "frac " << frac;
		/* the second: in the 24 T of Su-bar, not at TRN1u */
		EXPECT_GE(revs[1], subar2) << "frac " << frac;
		EXPECT_LE(revs[1] + 8, trn1) << "frac " << frac;
	}
}
