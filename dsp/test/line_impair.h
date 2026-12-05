/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    line_impair.h - impairments of an analogue telephone network for
 *                    netsim's line, each a class of its own, a sample at
 *                    a time, with no state but its own (line_impair_test
 *                    has them alone)
 *
 *    Carrier   the frequency offset and the phase jitter of a carrier
 *              system (FDM): its modulator's and demodulator's carriers
 *              differ by some Hz, and the supply's hum moves their phase
 *    Impulse   impulse noise: short bursts (switching, a ring signal on
 *              the pair beside)
 *    Hum       the supply's hum: 50 or 60 Hz and its odd harmonics
 *    Tones     single tones, each for a time, or one that sweeps (ETS 300
 *              114's interference: 16 2/3, 25, 50, 100 and 150 Hz, and 300
 *              to 3400 Hz)
 *
 *    A level of 0 dBm0 is a sine wave of 15770 rms here (G.711's): dbm0()
 *    gives the rms of a level.
 *
 *    Their levels are in the units of a 16 bit sample, their times in
 *    seconds of the line.
 */

#ifndef LINE_IMPAIR_H
#define LINE_IMPAIR_H

#include <math.h>
#include <stdio.h>
#include <string.h>

namespace impair {

/* pi (MSVC's math.h has no M_PI without a macro of its own) */
const double PI = 3.14159265358979323846;

/* the rms, in a 16 bit sample's units, of a sine wave of db dBm0 (0 dBm0
   is 3.17 dB below G.711's largest sine wave) */
inline double dbm0(double db)
{
	return 15770 * pow(10, db / 20);
}

/*
 *    A carrier system: the signal's spectrum moved by hz (a single
 *    sideband's carriers that differ), its phase moved by a sine of
 *    jitter_deg peak to peak at jitter_hz.  The signal's analytic form
 *    (a Hilbert transformer of TAPS taps, good from 200 Hz to the rate's
 *    half less 200 Hz) turned by the phase; the signal is DELAY samples
 *    late.  Not on: the samples as they are, with no delay.
 */
class Carrier {
public:
	enum { TAPS = 127, DELAY = TAPS / 2 };

	/* hz of offset, jitter_deg peak to peak at jitter_hz, on samples at
	   rate */
	void init(double hz, double jitter_deg, double jitter_hz, int rate)
	{
		memset(hist_, 0, sizeof(hist_));
		for (int n = 0; n < TAPS; n++) {
			int k = n - DELAY;
			/* the ideal transformer's 2 / (pi k) at odd k, in a
			   Blackman window */
			double w = 0.42 - 0.5 * cos(2 * PI * n / (TAPS - 1)) +
				0.08 * cos(4 * PI * n / (TAPS - 1));
			h_[n] = k & 1 ? (float)(2 / (PI * k) * w) : 0;
		}
		step_ = 2 * PI * hz / rate;
		jit_ = jitter_deg / 2 * PI / 180;
		jit_step_ = 2 * PI * jitter_hz / rate;
		phase_ = jit_phase_ = 0;
		pos_ = 0;
		on_ = hz != 0 || (jitter_deg != 0 && jitter_hz != 0);
	}
	/* on from now, with nothing set too (for a phase hit to come: the
	   delay is there from the start) */
	void keep_on() { on_ = true; }
	/* a phase hit: the phase deg degrees further from now on */
	void hit(double deg)
	{
		phase_ += deg * PI / 180;
	}
	/* on: an offset or a jitter set */
	bool on() const { return on_; }
	/* the next sample x through it */
	float run(float x)
	{
		if (!on_)
			return x;
		if (--pos_ < 0)
			pos_ = TAPS - 1;
		hist_[pos_] = hist_[pos_ + TAPS] = x;
		/* hist_[pos_ + k] is the sample k before x */
		float q = 0;
		for (int k = 0; k < TAPS; k += 2)
			q += h_[k] * hist_[pos_ + k];
		float i = hist_[pos_ + DELAY];
		double p = phase_ + jit_ * sin(jit_phase_);
		phase_ += step_;
		if (phase_ > PI)
			phase_ -= 2 * PI;
		else if (phase_ < -PI)
			phase_ += 2 * PI;
		jit_phase_ += jit_step_;
		if (jit_phase_ > PI)
			jit_phase_ -= 2 * PI;
		/* Re((i + jq) e^jp): the upper sideband hz higher */
		return (float)(i * cos(p) - q * sin(p));
	}

private:
	float h_[TAPS], hist_[2 * TAPS];
	double step_ = 0, phase_ = 0, jit_ = 0, jit_step_ = 0, jit_phase_ = 0;
	int pos_ = 0;
	bool on_ = false;
};

/*
 *    Impulse noise: a burst at a time, then (every > 0) one every that
 *    many seconds.  A burst is a 1000 Hz oscillation that starts at the
 *    peak and falls to a twentieth of it over its ms.
 */
class Impulse {
public:
	/* "<at s>:<peak>[:<ms>[:<every s>]]" (1 ms, once); false if it has
	   no time and peak */
	bool init(const char *e)
	{
		ms_ = 1;
		every_ = 0;
		on_ = sscanf(e, "%lf:%lf:%lf:%lf", &at_, &peak_, &ms_,
			     &every_) >= 2 && ms_ > 0;
		return on_;
	}
	/* on: set */
	bool on() const { return on_; }
	/* its value at t s of the line */
	float at(double t) const
	{
		if (!on_ || t < at_)
			return 0;
		double u = t - at_;
		if (every_ > 0)
			u = fmod(u, every_);
		if (u >= ms_ / 1000)
			return 0;
		/* e^-3 is a twentieth */
		return (float)(peak_ * exp(-3 * u / (ms_ / 1000)) *
			       cos(2 * PI * 1000 * u));
	}

private:
	double at_ = 0, peak_ = 0, ms_ = 1, every_ = 0;
	bool on_ = false;
};

/*
 *    The supply's hum: its frequency with the third harmonic at a half
 *    and the fifth at a quarter of its amplitude, the sum at the rms
 *    given.
 */
class Hum {
public:
	/* "<rms>[:<Hz>]" (60 Hz; a level of 0: none); false if it has no
	   level or a frequency that is not above 0 */
	bool init(const char *e)
	{
		hz_ = 60;
		bool ok = sscanf(e, "%lf:%lf", &rms_, &hz_) >= 1 &&
			rms_ >= 0 && hz_ > 0;
		on_ = ok && rms_ > 0;
		/* the sum's rms is a * sqrt((1 + 1/4 + 1/16) / 2) */
		a_ = rms_ / sqrt((1 + 0.25 + 0.0625) / 2);
		return ok;
	}
	/* on: set */
	bool on() const { return on_; }
	/* its value at t s of the line */
	float at(double t) const
	{
		if (!on_)
			return 0;
		double w = 2 * PI * hz_ * t;
		return (float)(a_ * (sin(w) + 0.5 * sin(3 * w) +
				     0.25 * sin(5 * w)));
	}

private:
	double rms_ = 0, hz_ = 60, a_ = 0;
	bool on_ = false;
};

/*
 *    Single tones: each a sine wave at its level from its time for its
 *    length, at one frequency or sweeping (linear) to another over that
 *    length.
 */
class Tones {
public:
	enum { MAX = 8 };

	/* "<rms>:<Hz>[:<to Hz>[:<at s>[:<for s>]]]", more after commas
	   (to its own frequency, from 0 s, for ever; a sweep needs its
	   length); false if one is not so */
	bool init(const char *e)
	{
		n_ = 0;
		while (*e) {
			if (n_ == MAX)
				return false;
			One &o = t_[n_];
			o.at = 0;
			o.len = -1;
			int k = sscanf(e, "%lf:%lf:%lf:%lf:%lf", &o.rms, &o.hz,
				       &o.to, &o.at, &o.len);
			if (k < 2 || o.rms < 0 || o.hz <= 0)
				return false;
			if (k < 3)
				o.to = o.hz;
			if (o.to != o.hz && o.len <= 0)
				return false;
			n_++;
			e = strchr(e, ',');
			if (!e)
				break;
			e++;
		}
		return n_ > 0;
	}
	/* on: one or more set */
	bool on() const { return n_ > 0; }
	/* their sum at t s of the line */
	float at(double t) const
	{
		double x = 0;
		for (int i = 0; i < n_; i++) {
			const One &o = t_[i];
			double u = t - o.at;
			if (u < 0 || (o.len > 0 && u >= o.len))
				continue;
			/* the phase: the frequency's integral */
			double c = o.hz * u;
			if (o.to != o.hz)
				c += (o.to - o.hz) * u * u / (2 * o.len);
			x += o.rms * 1.4142135623730951 * sin(2 * PI * c);
		}
		return (float)x;
	}

private:
	struct One {
		double rms, hz, to, at, len;
	} t_[MAX];
	int n_ = 0;
};

}

#endif
