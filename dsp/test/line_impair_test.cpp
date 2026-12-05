/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    line_impair_test.cpp - netsim's analogue impairments (line_impair.h)
 *                           alone: what each does to a known signal
 */

#include <math.h>

#include <vector>

#include <gtest/gtest.h>

#include "line_impair.h"

namespace {

const int RATE = 8000;
using impair::PI;

/* the amplitude and the phase (radians) of the hz part of x[from, to),
   x at RATE */
void part(const std::vector<float> &x, int from, int to, double hz,
	  double *amp, double *phase)
{
	double c = 0, s = 0;
	for (int n = from; n < to; n++) {
		c += x[n] * cos(2 * PI * hz * n / RATE);
		s += x[n] * sin(2 * PI * hz * n / RATE);
	}
	*amp = 2 * sqrt(c * c + s * s) / (to - from);
	*phase = atan2(c, s);
}

/* n samples of a sine of hz, amplitude 10000, through c */
std::vector<float> tone_through(impair::Carrier &c, double hz, int n)
{
	std::vector<float> y(n);
	for (int k = 0; k < n; k++)
		y[k] = c.run((float)(10000 * sin(2 * PI * hz * k / RATE)));
	return y;
}

/* a carrier that is not set leaves the samples as they are */
TEST(Carrier, OffIsExact)
{
	impair::Carrier c;
	c.init(0, 0, 0, RATE);
	EXPECT_FALSE(c.on());
	for (int k = 0; k < 100; k++)
		EXPECT_EQ(c.run((float)(k * 37 - 1000)), (float)(k * 37 - 1000));
}

/* an offset moves each tone of the voice band by its Hz, at the same
   level, and leaves nearly nothing at the tone's own frequency or at the
   other sideband */
TEST(Carrier, OffsetMovesTheSpectrum)
{
	for (double off : { 7.0, -5.0, 1.0 }) {
		for (double hz : { 300.0, 1000.0, 1800.0, 2600.0, 3400.0 }) {
			impair::Carrier c;
			c.init(off, 0, 0, RATE);
			ASSERT_TRUE(c.on());
			std::vector<float> y = tone_through(c, hz, 2 * RATE);
			double a, p;
			/* a whole second: every part a whole count of
			   cycles */
			part(y, RATE, 2 * RATE, hz + off, &a, &p);
			EXPECT_NEAR(a, 10000, 30) << off << " at " << hz;
			part(y, RATE, 2 * RATE, hz - off, &a, &p);
			EXPECT_LT(a, 30) << off << " at " << hz;
			part(y, RATE, 2 * RATE, hz, &a, &p);
			EXPECT_LT(a, 30) << off << " at " << hz;
		}
	}
}

/* the signal is Carrier::DELAY samples late, and no more */
TEST(Carrier, Delay)
{
	impair::Carrier c;
	/* (a jitter of nearly nothing: on, the phase as it was) */
	c.init(0, 1e-9, 60, RATE);
	ASSERT_TRUE(c.on());
	for (int k = 0; k < 400; k++) {
		float y = c.run(k == 100 ? 10000.f : 0.f);
		if (k == 100 + impair::Carrier::DELAY)
			EXPECT_NEAR(y, 10000, 1);
		else
			EXPECT_NEAR(y, 0, 1) << k;
	}
}

/* a jitter of d degrees peak to peak at f Hz: the phase of a tone, in
   windows of a few ms, moves over that range at that frequency */
TEST(Carrier, JitterMovesThePhase)
{
	const double deg = 20, f = 60, hz = 1800;
	impair::Carrier c;
	c.init(0, deg, f, RATE);
	std::vector<float> y = tone_through(c, hz, 2 * RATE);
	/* the phase in windows of 40 samples (9 cycles of the tone) */
	const int W = 40;
	std::vector<double> ph;
	for (int n = RATE / 2; n + W <= 2 * RATE; n += W) {
		double a, p;
		part(y, n, n + W, hz, &a, &p);
		EXPECT_NEAR(a, 10000, 300);
		ph.push_back(p);
	}
	double mean_c = 0, mean_s = 0;
	for (double p : ph) {
		mean_c += cos(p);
		mean_s += sin(p);
	}
	double mean = atan2(mean_s, mean_c), lo = 0, hi = 0, c60 = 0, s60 = 0;
	for (size_t k = 0; k < ph.size(); k++) {
		double d = remainder(ph[k] - mean, 2 * PI);
		lo = d < lo ? d : lo;
		hi = d > hi ? d : hi;
		double t = (double)(k * W) / RATE;
		c60 += d * cos(2 * PI * f * t);
		s60 += d * sin(2 * PI * f * t);
	}
	/* (a window of 5 ms takes 0.86 of a 60 Hz sine's peak) */
	EXPECT_NEAR((hi - lo) * 180 / PI, deg * 0.86, 2);
	/* nearly all of the movement is at f */
	double at_f = 2 * sqrt(c60 * c60 + s60 * s60) / ph.size();
	EXPECT_NEAR(at_f * 2 * 180 / PI, deg * 0.86, 2);
}

/* an offset and a jitter at once: the tone at its new frequency, less
   the part that the jitter moves to its sidebands */
TEST(Carrier, OffsetWithJitter)
{
	impair::Carrier c;
	c.init(5, 10, 50, RATE);
	std::vector<float> y = tone_through(c, 1000, 2 * RATE);
	double a, p;
	part(y, RATE, 2 * RATE, 1005, &a, &p);
	/* J0 of 5 degrees is 0.998, J1 0.0436 */
	EXPECT_NEAR(a, 9981, 40);
	part(y, RATE, 2 * RATE, 1055, &a, &p);
	EXPECT_NEAR(a, 436, 40);
	part(y, RATE, 2 * RATE, 955, &a, &p);
	EXPECT_NEAR(a, 436, 40);
}

/* a phase hit turns the signal by its degrees from then on, at the same
   level */
TEST(Carrier, PhaseHit)
{
	impair::Carrier c;
	c.init(0, 0, 0, RATE);
	c.keep_on();
	ASSERT_TRUE(c.on());
	std::vector<float> y(2 * RATE);
	for (int k = 0; k < 2 * RATE; k++) {
		if (k == RATE)
			c.hit(30);
		y[k] = c.run((float)(10000 * sin(2 * PI * 1000 * k / RATE)));
	}
	double a0, p0, a1, p1;
	part(y, RATE / 2, RATE, 1000, &a0, &p0);
	part(y, RATE + RATE / 2, 2 * RATE, 1000, &a1, &p1);
	EXPECT_NEAR(a0, 10000, 30);
	EXPECT_NEAR(a1, 10000, 30);
	EXPECT_NEAR(remainder(p1 - p0, 2 * PI) * 180 / PI, 30, 0.5);
}

/* a level in dBm0: G.711's 0 dBm0 sine wave, and 20 dB a tenth */
TEST(Level, Dbm0)
{
	EXPECT_NEAR(impair::dbm0(0), 15770, 1);
	EXPECT_NEAR(impair::dbm0(-20), 1577, 1);
	/* the largest sine wave of the mu-law, 3.17 dBm0, has its peak at
	   the law's largest value */
	EXPECT_NEAR(impair::dbm0(3.17) * sqrt(2.0), 32124, 150);
}

/* each tone at its level, its frequency and its time; a sweep goes
   through its frequencies at an even rate */
TEST(Tones, LevelsTimesAndSweep)
{
	impair::Tones t;
	EXPECT_FALSE(t.init("100"));
	EXPECT_FALSE(t.init("100:0"));
	/* a sweep without its length */
	EXPECT_FALSE(t.init("100:300:3400"));
	/* ETS 300 114's tones, 1 s each here */
	ASSERT_TRUE(t.init("1577:16.6667:16.6667:0:1,1577:25:25:1:1,"
			   "1577:50:50:2:1,1577:100:100:3:1,1577:150:150:4:1"));
	const double hz[5] = { 16.6667, 25, 50, 100, 150 };
	std::vector<float> x(6 * RATE);
	for (int n = 0; n < 6 * RATE; n++)
		x[n] = t.at((double)n / RATE);
	for (int k = 0; k < 5; k++) {
		double p2 = 0, a, p;
		for (int n = k * RATE; n < (k + 1) * RATE; n++)
			p2 += x[n] * x[n];
		EXPECT_NEAR(sqrt(p2 / RATE), 1577, 16) << hz[k];
		part(x, k * RATE, (k + 1) * RATE, hz[k], &a, &p);
		EXPECT_NEAR(a, 1577 * sqrt(2.0), 60) << hz[k];
	}
	/* none after the last */
	for (int n = 5 * RATE; n < 6 * RATE; n++)
		ASSERT_EQ(x[n], 0);

	/* one tone for ever */
	ASSERT_TRUE(t.init("100:50"));
	EXPECT_NE(t.at(1000.003), 0);

	/* 300 to 3400 Hz in 10 s from 2 s: at 7 s it is at 1850 Hz */
	ASSERT_TRUE(t.init("89:300:3400:2:10"));
	EXPECT_EQ(t.at(1.9), 0);
	EXPECT_EQ(t.at(12.1), 0);
	const int R = 48000;
	std::vector<float> w(R / 10);
	int zc = 0;
	for (int n = 0; n < R / 10; n++) {
		w[n] = t.at(6.95 + (double)n / R);
		if (n && (w[n] > 0) != (w[n - 1] > 0))
			zc++;
	}
	/* 0.1 s round 7 s: 185 cycles */
	EXPECT_NEAR(zc / 2.0, 185, 1.5);
}

/* a burst at its time and no other: its peak first, a twentieth of it at
   its end, nothing after; with a period, again each period */
TEST(Impulse, TimesAndShape)
{
	impair::Impulse i;
	EXPECT_FALSE(i.init("3"));
	ASSERT_TRUE(i.init("2.5:8000:4"));
	EXPECT_EQ(i.at(2.4999), 0);
	EXPECT_NEAR(i.at(2.5), 8000, 1);
	/* 1000 Hz: half a cycle later the other way, e^-0.375 of it */
	EXPECT_NEAR(i.at(2.5005), -8000 * exp(-0.375), 1);
	EXPECT_NEAR(i.at(2.5039999), 8000 * exp(-3) * cos(2 * PI * 3.9999), 2);
	EXPECT_EQ(i.at(2.5041), 0);
	EXPECT_EQ(i.at(7.5), 0);

	ASSERT_TRUE(i.init("1:5000:1:0.5"));
	int bursts = 0;
	bool was = false;
	for (int n = 0; n < 4 * RATE; n++) {
		bool is = i.at((double)n / RATE) != 0;
		bursts += is && !was;
		was = is;
	}
	/* at 1, 1.5, ..., 3.5 s */
	EXPECT_EQ(bursts, 6);
	EXPECT_NEAR(i.at(3.0), 5000, 1);
}

/* the hum's level is its rms, its parts the frequency, three and five
   times it, at 1, a half and a quarter */
TEST(Hum, LevelAndHarmonics)
{
	impair::Hum h;
	EXPECT_FALSE(h.init("x"));
	EXPECT_FALSE(h.init("100:0"));
	/* a level of 0: none */
	EXPECT_TRUE(h.init("0"));
	EXPECT_FALSE(h.on());
	EXPECT_EQ(h.at(0.004), 0);
	for (double hz : { 60.0, 50.0 }) {
		char e[32];
		snprintf(e, sizeof(e), hz == 60 ? "100" : "100:%g", hz);
		ASSERT_TRUE(h.init(e));
		std::vector<float> x(RATE);
		double p2 = 0;
		for (int n = 0; n < RATE; n++) {
			x[n] = h.at((double)n / RATE);
			p2 += x[n] * x[n];
		}
		EXPECT_NEAR(sqrt(p2 / RATE), 100, 0.5);
		double a1, a3, a5, p;
		part(x, 0, RATE, hz, &a1, &p);
		part(x, 0, RATE, 3 * hz, &a3, &p);
		part(x, 0, RATE, 5 * hz, &a5, &p);
		EXPECT_NEAR(a3 / a1, 0.5, 0.01);
		EXPECT_NEAR(a5 / a1, 0.25, 0.01);
	}
}

}
