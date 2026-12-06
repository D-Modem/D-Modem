/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dsp_util.cpp - small DSP building blocks for the open data pumps
 *
 */

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

#include "dm_types.h"
#include "dsp.h"
#include "vec4.h"

namespace dsp {


/*
 *    oscillator
 */

/* freq Hz at srate samples/s: only the increment changes, so the phase
   is continuous */
void Osc::set_freq(float freq, s32 srate)
{
	inc = static_cast<double>(freq) / srate;
}

/* sin(x) and cos(x) for |x| <= pi/4, as polynomials (Taylor series to
   x^15 and x^14: the error is below 1e-16, far below a float's step) */
static constexpr void sincos_small(double x, double *s, double *c)
{
	const double x2 = x * x;
	*s = x * (1 + x2 * (-1.0 / 6 + x2 * (1.0 / 120 + x2 * (-1.0 / 5040 +
	     x2 * (1.0 / 362880 + x2 * (-1.0 / 39916800 +
	     x2 * (1.0 / 6227020800.0 + x2 * (-1.0 / 1307674368000.0))))))));
	*c = 1 + x2 * (-0.5 + x2 * (1.0 / 24 + x2 * (-1.0 / 720 +
	     x2 * (1.0 / 40320 + x2 * (-1.0 / 3628800 +
	     x2 * (1.0 / 479001600 + x2 * (-1.0 / 87178291200.0)))))));
}

/* points of the oscillators' table in one cycle */
#define OSC_TABLE 256

/* sin(2 pi k / OSC_TABLE) and cos(2 pi k / OSC_TABLE) for k = 0 to
   OSC_TABLE, from sincos_small() at compile time (thus the same on all
   platforms, with no C library call) */
struct OscTable {
	double s[OSC_TABLE + 1]{}, c[OSC_TABLE + 1]{};

	/* fills the table: the quadrant, then an angle of at most pi/4
	   from its nearer edge */
	constexpr OscTable()
	{
		for (s32 k = 0; k <= OSC_TABLE; k++) {
			s32 q = k / (OSC_TABLE / 4), r = k % (OSC_TABLE / 4);
			double s0 = 0, c0 = 0, cs = 0, sn = 0;
			if (2 * r <= OSC_TABLE / 4)
				sincos_small(r * (2 * M_PI / OSC_TABLE), &s0, &c0);
			else
				sincos_small((OSC_TABLE / 4 - r) *
					     (2 * M_PI / OSC_TABLE), &c0, &s0);
			switch (q & 3) {
			case 0: cs = c0; sn = s0; break;
			case 1: cs = -s0; sn = c0; break;
			case 2: cs = -c0; sn = -s0; break;
			default: cs = s0; sn = -c0; break;
			}
			c[k] = cs;
			s[k] = sn;
		}
	}
};

/* the table, made by the compiler */
static constexpr OscTable osc_table;

/* cos(2 pi ph) and sin(2 pi ph) for ph in cycles, 0 <= ph < 1, into *c
   and *s: the table's point k at or below ph, then the angle d from it
   (at most 2 pi / OSC_TABLE) by sin(a + d) = sin a cos d + cos a sin d,
   with sin d and cos d to d^4 (the error is below 1e-10, far below a
   float's step).  It needs no SIMD and no C library call */
static inline void sincos_cycles(double ph, float *c, float *s)
{
	const double t = ph * OSC_TABLE;
	const s32 k = static_cast<s32>(t) & (OSC_TABLE - 1);
	const double d = (t - k) * (2 * M_PI / OSC_TABLE), d2 = d * d;
	const double sd = d * (1 - d2 * (1.0 / 6));
	const double cd = 1 - d2 * (0.5 - d2 * (1.0 / 24));
	const double a = osc_table.s[k], b = osc_table.c[k];
	*c = static_cast<float>(b * cd - a * sd);
	*s = static_cast<float>(a * cd + b * sd);
}

/* points of the arctangent table over 0 to 1 */
#define ATAN_TABLE 256

/*
 *    Returns atan(x) for 0 <= x <= 1 with no C library call, by Euler's
 *    series: atan(x) = x / (1 + x^2) times the sum over n of the product
 *    over k = 1 .. n of 2 k x^2 / ((2 k + 1) (1 + x^2)).  Each term is
 *    less than half the one before, thus 64 terms reach far below a
 *    double's step.  It is plain arithmetic: the compiler can run it.
 */
static constexpr double atan_series(double x)
{
	const double q = x * x / (1 + x * x);
	double term = 1, sum = 1;
	for (s32 k = 1; k <= 64; k++) {
		term *= 2.0 * k / (2.0 * k + 1) * q;
		sum += term;
	}
	return x / (1 + x * x) * sum;
}

/* atan(k / ATAN_TABLE) for k = 0 to ATAN_TABLE */
struct AtanTable {
	double a[ATAN_TABLE + 1]{};

	/* fills the table from atan_series() */
	constexpr AtanTable()
	{
		for (s32 k = 0; k <= ATAN_TABLE; k++)
			a[k] = atan_series(static_cast<double>(k) / ATAN_TABLE);
	}
};

/* the table, made by the compiler */
static constexpr AtanTable atan_table;

/*
 *    Returns atan2(y, x).  With r the smaller of |x| and |y| over the
 *    larger (0 to 1) and the table point k / ATAN_TABLE nearest to it,
 *    atan(r) = atan(k / N) + atan(t), t = (r - k / N) / (1 + r k / N),
 *    |t| <= 1 / (2 N); atan(t) to t^5 (the error is below 1e-16).  The
 *    octant then gives the angle.
 */
double dsp_atan2(double y, double x)
{
	const double ax = fabs(x), ay = fabs(y);
	double r, a, rk, t, t2;
	s32 k;
	bool swap = ay > ax;

	if (ax == 0 && ay == 0) {
		a = std::signbit(x) ? M_PI : 0.0;
		return std::signbit(y) ? -a : a;
	}
	r = swap ? ax / ay : ay / ax;
	k = static_cast<s32>(r * ATAN_TABLE + 0.5);
	rk = static_cast<double>(k) / ATAN_TABLE;
	t = (r - rk) / (1 + r * rk);
	t2 = t * t;
	a = atan_table.a[k] + t * (1 - t2 * (1.0 / 3 - t2 * (1.0 / 5)));
	if (swap)
		a = M_PI / 2 - a;
	if (x < 0)
		a = M_PI - a;
	return std::signbit(y) ? -a : a;
}

/* sin(2 pi phase), then one sample on */
float Osc::next()
{
	float c, v;
	sincos_cycles(phase, &c, &v);
	phase += inc;
	/* (floor() only when the phase leaves 0 .. 1: once a cycle) */
	if (phase >= 1 || phase < 0)
		phase -= floor(phase);
	return v;
}

/* exp(j 2 pi phase), then one sample on */
cplx Osc::next_cplx()
{
	cplx v;
	sincos_cycles(phase, &v.re, &v.im);
	phase += inc;
	/* (floor() only when the phase leaves 0 .. 1: once a cycle) */
	if (phase >= 1 || phase < 0)
		phase -= floor(phase);
	return v;
}


/*
 *    biquads (RBJ audio EQ cookbook forms)
 */

/* stores the coefficients divided by a0 and clears the state */
void Biquad::set(double nb0, double nb1, double nb2, double a0, double na1,
		 double na2)
{
	b0 = nb0 / a0;
	b1 = nb1 / a0;
	b2 = nb2 / a0;
	a1 = na1 / a0;
	a2 = na2 / a0;
	z1 = z2 = 0;
}

/* band pass, 0 dB peak gain at freq Hz, bandwidth freq / q */
void Biquad::bandpass(float freq, float q, s32 srate)
{
	double w = 2 * M_PI * freq / srate;
	double alpha = sin(w) / (2 * q);
	set(alpha, 0, -alpha, 1 + alpha, -2 * cos(w), 1 - alpha);
}

/* low pass with its corner at freq Hz (q 0.707: Butterworth) */
void Biquad::lowpass(float freq, float q, s32 srate)
{
	double w = 2 * M_PI * freq / srate;
	double alpha = sin(w) / (2 * q);
	double c = cos(w);
	set((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + alpha, -2 * c, 1 - alpha);
}

/* high pass with its corner at freq Hz (q 0.707: Butterworth) */
void Biquad::highpass(float freq, float q, s32 srate)
{
	double w = 2 * M_PI * freq / srate;
	double alpha = sin(w) / (2 * q);
	double c = cos(w);
	set((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + alpha, -2 * c, 1 - alpha);
}


/*
 *    Goertzel
 */

/* a detector for freq Hz over blocks of block samples, state cleared */
void Goertzel::init(float freq, s16 block, s32 srate)
{
	*this = Goertzel();
	coef = 2 * cos(2 * M_PI * freq / srate);
	len = block;
}

/* one sample in; at the end of a block power gets the tone's mean
   square (A^2 / 2 for a sine of amplitude A at freq), the filter starts
   over and 1 is returned, else 0 */
s16 Goertzel::run(float x)
{
	float s = x + coef * s1 - s2;
	s2 = s1;
	s1 = s;
	if (++n < len)
		return 0;
	/* |X(k)|^2 scaled so that a sine of amplitude A gives A^2/2 */
	power = (s1 * s1 + s2 * s2 - coef * s1 * s2) * 2 /
		(static_cast<float>(len) * len);
	s1 = s2 = 0;
	n = 0;
	return 1;
}


/* single pole smoothing with a time constant of time_const_sec at
   srate (one sample at the least), power back to 0 */
void PowerMeter::init(float time_const_sec, s32 srate)
{
	alpha = 1.0f / (time_const_sec * srate);
	if (alpha > 1)
		alpha = 1;
	power = 0;
}


/*
 *    V.22 scrambler: polynomial 1 + x^-14 + x^-17.  Like the
 *    recommendation requires, 64 consecutive ones on the line invert
 *    the next bit on both sides.
 */

/* see dsp.h */
s16 V22Scrambler::scramble(s16 bit)
{
	s16 out = (bit ^ (reg >> 13) ^ (reg >> 16)) & 1;
	if (ones >= 64) {
		out ^= 1;
		ones = 0;
	}
	ones = out ? ones + 1 : 0;
	reg = (reg << 1) | out;
	return out;
}

/* the inverse of scramble(): the line bit goes into the register, and
   after 64 ones on the line the next output bit is inverted back */
s16 V22Scrambler::descramble(s16 bit)
{
	s16 out = (bit ^ (reg >> 13) ^ (reg >> 16)) & 1;
	if (ones >= 64) {
		out ^= 1;
		ones = 0;
	}
	ones = bit ? ones + 1 : 0;
	reg = (reg << 1) | (bit & 1);
	return out;
}


/*
 *    root raised cosine pulse with unit energy per symbol
 */

/* t in symbol periods, alpha the roll off; the closed form, with its
   limits at t = 0 and |t| = 1 / (4 alpha) */
float rrc_pulse(float t, float alpha)
{
	double x;
	if (fabs(t) < 1e-6)
		return 1 - alpha + 4 * alpha / M_PI;
	if (alpha > 0 && fabs(fabs(4 * alpha * t) - 1) < 1e-6) {
		x = M_PI / (4 * alpha);
		return alpha / sqrt(2) *
			((1 + 2 / M_PI) * sin(x) + (1 - 2 / M_PI) * cos(x));
	}
	x = M_PI * t;
	return (sin(x * (1 - alpha)) + 4 * alpha * t * cos(x * (1 + alpha))) /
		(x * (1 - 16 * alpha * alpha * t * t));
}


/*
 *    DTMF generator
 */

static const char dtmf_keys[] = "123A456B789C*0#D";
static const float dtmf_lo[] = { 697, 770, 852, 941 };
static const float dtmf_hi[] = { 1209, 1336, 1477, 1633 };

/* the tone pair of digit (0-9, *, #, A-D, a-d) at srate, from phase 0;
   0, or -1 (state unchanged) when it is no DTMF digit */
s16 DtmfGen::set(char digit, s32 srate, bool digital)
{
	const char *p;
	s16 i;
	if (digit >= 'a' && digit <= 'd')
		digit -= 'a' - 'A';
	p = strchr(dtmf_keys, digit);
	if (!p || !digit)
		return -1;
	i = p - dtmf_keys;
	*this = DtmfGen();
	lo.set_freq(dtmf_lo[i / 4], srate);
	hi.set_freq(dtmf_hi[i % 4], srate);
	/* high group 2 dB above low group (twist), about -8 dBFS total:
	   -11.5 dBm0 and -9.5 dBm0 (0 dBm0: an rms of 16024); 5.5 dB
	   more on a digital line */
	amp_lo = digital ? 11330 : 6000;
	amp_hi = digital ? 14300 : 7550;
	return 0;
}


/* the next sample of the low and high group tones together */
float DtmfGen::next()
{
	return amp_lo * lo.next() + amp_hi * hi.next();
}

/*
 *    DTMF detector
 */

/* see dsp.h: by default blocks of 205 samples at 8000 Hz (the bins
   39 Hz apart, half the spacing of the tones), as many ms at srate */
void DtmfDetect::init(s32 srate, s16 block8k)
{
	*this = DtmfDetect();
	n_block = static_cast<s16>((block8k * srate + 4000) / 8000);
	n[1] = static_cast<s16>(-(n_block / 2));
	for (s16 k = 0; k < 4; k++) {
		coef[k] = 2 * cosf(2 * static_cast<float>(M_PI) * dtmf_lo[k] /
				   srate);
		coef[4 + k] = 2 * cosf(2 * static_cast<float>(M_PI) *
				       dtmf_hi[k] / srate);
	}
}

/* see dsp.h: a block is a digit when it is not too quiet (-50 dBFS
   rms), each tone is -40 dBm0 or more (ES 201 235-4 4.2.1.4), the
   strongest tone of each group is 6 dB above the others of its group,
   the two together have 70 per cent of the block's energy (speech and
   noise spread theirs), and the high one is within 10.5 dB of the low
   one, in the two directions (ES 201 235-4 4.2.1.3: 6 dB on a digital
   line, 10 dB on an analogue one) */
char DtmfDetect::classify(float e, const float *p, bool hold) const
{
	static const char keys[] = "123A456B789C*0#D";
	/* -40 dBm0 (0 dBm0: an rms of 16024): a Goertzel power of
	   (rms * n)^2 / 2 for a sine wave on the filter's frequency */
	const float rms40 = 160.24f;
	const float floor40 = 0.5f * rms40 * rms40 * n_block * n_block;
	s16 lo = 0, hi = 4;

	if (!hold && e < static_cast<float>(n_block) * 100.0f * 100.0f)
		return 0;
	for (s16 k = 1; k < 4; k++) {
		if (p[k] > p[lo])
			lo = k;
		if (p[4 + k] > p[hi])
			hi = 4 + k;
	}
	for (s16 k = 0; k < 4; k++) {
		if (k != lo && p[k] * 4 > p[lo])
			return 0;
		if (4 + k != hi && p[4 + k] * 4 > p[hi])
			return 0;
	}
	if (2 * (p[lo] + p[hi]) < (hold ? 0.3f : 0.7f) * n_block * e)
		return 0;
	if (!hold && (p[lo] < floor40 || p[hi] < floor40))
		return 0;
	if (p[hi] < p[lo] * 0.0891f || p[hi] > p[lo] * 11.2f)
		return 0;
	return keys[lo * 4 + hi - 4];
}

/* see dsp.h */
DtmfDetect::Event DtmfDetect::sample(float x)
{
	float p[8];
	Event ev = NONE;

	for (s16 b = 0; b < 2; b++) {
		if (n[b] < 0) {
			n[b]++;
			continue;
		}
		for (s16 k = 0; k < 8; k++) {
			float s = x + coef[k] * s1[b][k] - s2[b][k];
			s2[b][k] = s1[b][k];
			s1[b][k] = s;
		}
		energy[b] += x * x;
		if (++n[b] < n_block)
			continue;
		for (s16 k = 0; k < 8; k++)
			p[k] = s1[b][k] * s1[b][k] + s2[b][k] * s2[b][k] -
				coef[k] * s1[b][k] * s2[b][k];
		char d = classify(energy[b], p);
		if (digit) {
			/* (a block that holds it, at its level: on still) */
			if (classify(energy[b], p, true) == digit &&
			    energy[b] * 4 >= ref)
				misses = 0;
			else if (++misses >= 2) {
				digit = 0;
				ev = OFF;
			}
		} else if (d && d == last) {
			digit = d;
			ref = energy[b];
			misses = 0;
			ev = ON;
		}
		last = d;
		for (s16 k = 0; k < 8; k++)
			s1[b][k] = s2[b][k] = 0;
		energy[b] = 0;
		n[b] = 0;
	}
	return ev;
}

/*
 *    Call progress tones: ringing and busy
 */

#define CT_BLOCK_MS     20
#define CT_SEG_MIN      (300 / CT_BLOCK_MS)     /* a segment counts */
#define CT_RING_MIN     (600 / CT_BLOCK_MS)     /* of tone: a ring */
#define CT_DROP_MAX     2                       /* blocks of a dropout */
#define CT_GAP          (300 / CT_BLOCK_MS)     /* of quiet: a ring ends */

/* see dsp.h */
void CallToneDetect::init(s32 srate)
{
	static const float f[5] = { 400, 425, 440, 450, 480 };

	*this = CallToneDetect();
	len = srate * CT_BLOCK_MS / 1000;
	for (s16 k = 0; k < 5; k++)
		g[k].init(f[k], len, srate);
	ans[0].init(2100, len, srate);
	ans[1].init(2225, len, srate);
	band.bandpass(480, 1.2f, srate);
	drop = CT_GAP;
	ans_drop[0] = ans_drop[1] = CT_GAP;
}

/* see dsp.h */
void CallToneDetect::sample(float x)
{
	float b = band.run(x);

	energy += x * x;
	band_energy += b * b;
	for (s16 k = 0; k < 5; k++)
		g[k].run(x);
	ans[0].run(x);
	ans[1].run(x);
	if (++n < len)
		return;
	block();
	n = 0;
	energy = band_energy = 0;
}

/* a block of the ringing tone when not too quiet (-50 dBFS rms) and one
   of its frequencies, or one of its pairs, has 60 per cent of the
   block's energy (speech and noise spread theirs); of the busy tone's
   band when that has half of it.  A ring is the burst of segments,
   each 0.3 s of the tone at least, that comes to 0.6 s of them; it ends
   after 0.3 s without.  The band on and off in runs of 0.2 to 0.8 s,
   four times on, is a busy cadence.  An answer tone is 0.3 s of blocks
   with 60 per cent of their energy at its frequency (ANSam's phase
   reversals may cost a block or two), once until it has gone. */
void CallToneDetect::block()
{
	float e = energy / len, t = 0;
	bool on, b;

	for (s16 k = 0; k < 5; k++)
		t = std::max(t, g[k].power);
	t = std::max(t, g[2].power + g[4].power);       /* 440 + 480 */
	t = std::max(t, g[0].power + g[3].power);       /* 400 + 450 */
	on = e > 100.0f * 100.0f && t > 0.6f * e;
	b = e > 100.0f * 100.0f && band_energy > 0.5f * energy;

	if (on) {
		if (drop > CT_DROP_MAX)
			seg = 0;
		drop = 0;
		if (++seg == CT_SEG_MIN)
			burst += CT_SEG_MIN;
		else if (seg > CT_SEG_MIN)
			burst++;
		if (!ringing && burst >= CT_RING_MIN) {
			ringing = true;
			rings++;
		}
	} else if (++drop == CT_GAP) {
		seg = burst = 0;
		ringing = false;
	}
	if (ringing && on)
		since_ring = 0;
	else
		since_ring++;

	for (s16 k = 0; k < 2; k++) {
		if (e > 100.0f * 100.0f && ans[k].power > 0.6f * e) {
			if (ans_drop[k] > CT_DROP_MAX)
				ans_run[k] = 0;
			ans_drop[k] = 0;
			if (++ans_run[k] == CT_SEG_MIN)
				answer[k]++;
		} else {
			ans_drop[k]++;
		}
	}

	if (b == (band_on != 0)) {
		band_run++;
	} else {
		s32 ms = band_run * CT_BLOCK_MS;
		if (ms >= 200 && ms <= 800)
			rounds += band_on;
		else
			rounds = 0;
		band_on = b;
		band_run = 1;
		if (rounds >= 4) {
			rounds = 0;
			busy++;
		}
	}
}

/*
 *    Calling tones: CNG, V.25's CT
 */

#define CNG_RUN_CUT     (200 / CT_BLOCK_MS)     /* blocks of a burst */
#define CNG_RUN_MIN     (360 / CT_BLOCK_MS)     /* cut short; of one */
#define CNG_RUN_MAX     (800 / CT_BLOCK_MS)

/* see dsp.h */
void CngDetect::init(s32 srate, s16 freq)
{
	*this = CngDetect();
	len = srate * CT_BLOCK_MS / 1000;
	for (s16 k = 0; k < 3; k++)
		tone[k].init(freq - 25 + 25 * k, len, srate);
	ans.init(2100, len, srate);
	drop = CT_GAP;
}

/* see dsp.h */
void CngDetect::sample(float x)
{
	energy += x * x;
	for (auto &t : tone)
		t.run(x);
	ans.run(x);
	if (++n < len)
		return;
	block();
	n = 0;
	energy = 0;
}

/* see dsp.h: a run ends on its second block off (one is a dropout) */
void CngDetect::block()
{
	float e = energy / len, rest = e - ans.power;
	float t = std::max(tone[0].power, std::max(tone[1].power,
						   tone[2].power));
	bool on = rest > 100.0f * 100.0f && t > 0.6f * rest;

	if (on) {
		if (drop > 1)
			run = 0;
		drop = 0;
		run++;
		return;
	}
	if (++drop == 2) {
		if (run >= CNG_RUN_MIN && run <= CNG_RUN_MAX)
			bursts++;
		else if (run >= CNG_RUN_CUT && run < CNG_RUN_MIN)
			cut++;
		run = 0;
	}
}

/*
 *    Who is calling (CallerListen)
 */

/* the tones: CT, CI's two, CNG, V.8 bis's CRe (two), its others, V.21's
   high channel, the answer tones */
static const float CALLER_TONES[CallerListen::NTONES] = {
	1300, 980, 1030, 1080, 1130, 1180, 1100, 1375, 2002, 400, 650, 1529,
	1650, 1850, 2100, 2150, 2225,
};
/* (V.21's low channel: the five from CL_CI0, its band of 980 to 1180 Hz,
   which keyed FSK spreads over) */
enum { CL_CT, CL_CI0, CL_CNG = 6, CL_CRE0, CL_CRE1 };
#define CL_SPEECH_MIN   (150.0f * 150.0f)  /* a block's mean square */
#define CL_TONE_RUN     5                  /* blocks: 100 ms */

/* see dsp.h */
void CallerListen::init(s32 srate)
{
	*this = CallerListen();
	len = static_cast<s16>(srate * 20 / 1000);
	for (s16 k = 0; k < NTONES; k++)
		g[k].init(CALLER_TONES[k], len, srate);
}

/* see dsp.h */
void CallerListen::sample(float x)
{
	energy += x * x;
	for (auto &t : g)
		t.run(x);
	if (++n < len)
		return;
	block();
	n = 0;
	energy = 0;
}

/* see dsp.h */
void CallerListen::block()
{
	float e = energy / len, top = 0, second = 0;

	for (const auto &t : g) {
		if (t.power > top) {
			second = top;
			top = t.power;
		} else if (t.power > second) {
			second = t.power;
		}
	}
	bool loud = e > CL_SPEECH_MIN;
	run_ct = loud && g[CL_CT].power > 0.6f * e ? run_ct + 1 : 0;
	float ci = 0;
	for (s16 k = CL_CI0; k < CL_CI0 + 5; k++)
		ci += g[k].power;
	run_ci = loud && ci > 0.6f * e ? run_ci + 1 : 0;
	run_cre = loud && g[CL_CRE0].power + g[CL_CRE1].power > 0.6f * e ?
		run_cre + 1 : 0;
	if (run_ct >= CL_TONE_RUN || run_ci >= CL_TONE_RUN ||
	    run_cre >= CL_TONE_RUN)
		modem = true;
	/* (V.21's keyed FSK spreads, its band holds it all the same) */
	if (loud && top + second < 0.4f * e && ci < 0.4f * e)
		speech_blocks++;
}

/*
 *    Ring signal
 */

/* see dsp.h: two sections of 80 Hz low pass, the envelope's time
   constant 100 ms */
void RingDetect::init(s32 srate_)
{
	*this = RingDetect();
	srate = srate_;
	lp[0].lowpass(80, 0.707f, srate);
	lp[1].lowpass(80, 0.707f, srate);
	decay = 1.0f / (0.1f * srate);
}

/* see dsp.h */
bool RingDetect::sample(float x)
{
	float y = lp[1].run(lp[0].run(x)), a = fabsf(y);
	bool pulse = false;

	if (a > env)
		env = a;
	else
		env -= decay * env;
	if (!on) {
		if (env > 4000) {
			if (++on_samples > srate / 20) {
				on = true;
				off_samples = 0;
			}
		} else {
			on_samples = 0;
		}
	} else if (env < 1500) {
		if (++off_samples > srate * 3 / 20) {
			on = false;
			on_samples = 0;
		}
	} else {
		off_samples = 0;
	}
	if (a > 100) {
		s16 s = y > 0 ? 1 : -1;
		pulse = on && s > 0 && sign < 0;
		sign = s;
	}
	return pulse;
}

/*
 *    8000 <-> 9600 Hz and 9600 <-> 16000 Hz sample rate conversion
 *    through 48 kHz
 */
#define RS_LEN  480     /* prototype taps at 48 kHz */

static float rs_h6[RS_LEN], rs_h5[RS_LEN], rs_h3[RS_LEN];

/* the modified Bessel function I0(x), by its power series (40 terms),
   for the Kaiser window */
static double bessel_i0(double x)
{
	double s = 1, t = 1;
	s16 k;
	for (k = 1; k < 40; k++) {
		t *= (x / (2 * k)) * (x / (2 * k));
		s += t;
	}
	return s;
}

/* the low pass prototype at 48 kHz, cut off at 3870 Hz, Kaiser window
   (beta 7: about 70 dB), sorted into L phases of RS_LEN / L taps */
static void rs_design(float *h, s16 L)
{
	const double fc = 3870.0 / 48000, beta = 7.0;
	s16 n, taps = RS_LEN / L;
	for (n = 0; n < RS_LEN; n++) {
		double m = n - (RS_LEN - 1) / 2.0, r = 2 * m / (RS_LEN - 1);
		double s = m == 0 ? 2 * fc : sin(2 * M_PI * fc * m) / (M_PI * m);
		double w = bessel_i0(beta * sqrt(1 - r * r)) / bessel_i0(beta);
		/* gain L: each output sees one phase of the zero stuffed
		   input */
		h[(n % L) * taps + n / L] = static_cast<float>(L * s * w);
	}
}

/* the prototype tables, once (std::call_once from Resampler::init) */
static void rs_tables(void)
{
	rs_design(rs_h6, 6);
	rs_design(rs_h5, 5);
	rs_design(rs_h3, 3);
}

/* up / down must be 6/5 (8000 -> 9600 Hz), 5/6 (9600 -> 8000 Hz), 5/3
   (9600 -> 16000 Hz) or 3/5 (16000 -> 9600 Hz): 0, else -1; the shared
   tables are built on the first call */
s16 Resampler::init(s16 up, s16 down)
{
	static std::once_flag once;
	std::call_once(once, rs_tables);
	if (!((up == 6 && down == 5) || (up == 5 && down == 6) ||
	      (up == 5 && down == 3) || (up == 3 && down == 5)))
		return -1;
	*this = Resampler();
	L = up;
	M = down;
	taps = RS_LEN / L;
	h = L == 6 ? rs_h6 : L == 5 ? rs_h5 : rs_h3;
	zeros = taps;           /* the history starts at 0 */
	return 0;
}

/* one output: phase hp of the filter on the history b (newest first),
   as four partial sums (vec4.h; taps is a multiple of 4) */
static inline float rs_dot(const float *hp, const float *b, s16 taps)
{
	vec4 y = vec4_splat(0);
	const s32 n = taps;
	for (s32 k = 0; k < n; k += 4)
		y = y + vec4_load(hp + k) * vec4_load(b + k);
	return vec4_sum(y);
}

/* x into the history, then every output due before the next input:
   phase t of the polyphase filter, t stepping by M modulo L.  (Two
   outputs of one input are summed side by side; a history all of zeros
   gives +0 without the sums, as they would.) */
s16 Resampler::run(float x, float out[2])
{
	s16 n = 0;
	/* the history twice over, so that it reads as one block */
	if (--pos < 0)
		pos = taps - 1;
	hist[pos] = hist[pos + taps] = x;
	if (x == 0) {
		if (zeros < taps)
			zeros++;
	} else
		zeros = 0;
	const float *b = hist + pos;
	if (zeros >= taps) {
		/* each product +-0, the sum from +0: +0 */
		while (t < L) {
			out[n++] = 0;
			t += M;
		}
	} else if (t < L && t + M < L) {
		const float *h0 = h + t * taps, *h1 = h + (t + M) * taps;
		vec4 y0 = vec4_splat(0), y1 = y0;
		const s32 nt = taps;
		for (s32 k = 0; k < nt; k += 4) {
			const vec4 bv = vec4_load(b + k);
			y0 = y0 + vec4_load(h0 + k) * bv;
			y1 = y1 + vec4_load(h1 + k) * bv;
		}
		out[n++] = vec4_sum(y0);
		out[n++] = vec4_sum(y1);
		t += 2 * M;
		while (t < L) {         /* (none for these L, M) */
			out[n++] = rs_dot(h + t * taps, b, taps);
			t += M;
		}
	} else {
		while (t < L) {
			out[n++] = rs_dot(h + t * taps, b, taps);
			t += M;
		}
	}
	t -= L;
	return n;
}

} // namespace dsp
