/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v92_pf_line.h - a simulated TRN2u for the prefilter design of the
 *    V.92 digital modem (V92Up::pf_design()), without a call: random
 *    TRN2u points through a line of first order high and low passes,
 *    with Gaussian noise, into the network's G.711 levels.  The
 *    benchmark (v92_pf_bench) and the test (v92_pf_test) share it.
 */
#ifndef DMODEM_V92_PF_LINE_H
#define DMODEM_V92_PF_LINE_H

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <memory>

#include "v90.h"
#include "v92.h"

namespace dsp {

/* one simulated line */
struct V92PfLine {
	const char *name;
	f64 hp_hz;      /* first order high pass, 0 none */
	f64 lp_hz;      /* first order low pass, 0 none */
	f64 noise;      /* rms before the codec, in linear levels */
	u32 seed;
};

/* the lines of the benchmark and the test: a clean one, and low passes
   with a high pass and noise, as the analogue loops of real lines */
static const V92PfLine v92_pf_lines[] = {
	{ "clean", 0, 0, 0, 1 },
	{ "lp3400_n5", 300, 3400, 5, 2 },
	{ "lp3000_n10", 300, 3000, 10, 3 },
	{ "lp3000_n15", 300, 3000, 15, 4 },
	{ "lp3000_n20", 300, 3000, 20, 5 },
	{ "lp2500_n10", 300, 2500, 10, 6 },
	{ "lp2500_n20", 300, 2500, 20, 7 },
	{ "lp2000_n15", 200, 2000, 15, 8 },
	{ "lp1500_n30", 200, 1500, 30, 9 },
};

/* a small random generator of its own (the same numbers on all
   systems): the next 24 bits */
static inline u32 v92_pf_rand(u32 *st)
{
	*st = *st * 1103515245u + 12345u;
	return (*st >> 8) & 0xFFFFFF;
}

/* Gaussian noise of unit power from st (Box-Muller, never log(0)) */
static inline f64 v92_pf_gauss(u32 *st)
{
	f64 u1 = (v92_pf_rand(st) + 1.0) / 16777217.0,
	    u2 = (v92_pf_rand(st) + 1.0) / 16777217.0;
	return sqrt(-2 * log(u1)) * cos(2 * M_PI * u2);
}

/* the nearest G.711 level (A-law when alaw) to x, with its sign */
static inline f32 v92_pf_codec(s16 alaw, f64 x)
{
	f64 a = fabs(x), best = 0;
	for (s16 i = 0; i < 128; i++) {
		f64 v = v90_ucode_linear(alaw, i);
		if (fabs(v - a) < fabs(best - a))
			best = v;
	}
	return static_cast<f32>(x < 0 ? -best : best);
}

/**
 * Make a V92Up as it is when TRN2u is long enough for the design:
 * the decisions in dring and the network's samples in buf.
 *
 * @param l     the line
 * @param alaw  1 for A-law, 0 for mu-law
 * @return      the state (on the heap: it is large)
 */
static inline std::unique_ptr<V92Up> v92_pf_make(const V92PfLine &l,
						 s16 alaw)
{
	/* (the main tap's gain, and the symbols of the simulation: a
	   real call has the same number before the design starts) */
	const f64 gain = 3000;
	const s32 nsym = V92_PF_FIT + 64;
	auto u = std::make_unique<V92Up>();
	memset(static_cast<void *>(u.get()), 0, sizeof(V92Up));
	u->alaw = alaw;
	u->pf_ok = 1;
	u->ia.lmax = 128;
	u->ia.ltot = 192;
	u->up_mask = 0x7FFFF;
	u->e2u_sym = 1000;
	u->sym = u->e2u_sym + nsym;
	u->eqL = 100;

	/* the filters' coefficients: y = a y + (1 - a) x for the low
	   pass, y = b (y + x - x') for the high pass */
	const f64 a = l.lp_hz > 0 ? exp(-2 * M_PI * l.lp_hz / 8000) : 0,
		  b = l.hp_hz > 0 ? exp(-2 * M_PI * l.hp_hz / 8000) : 1;
	f64 ylp = 0, yhp = 0, xprev = 0;
	u32 st = l.seed;
	for (s32 s = u->sym - V92_DR + 1; s < u->sym; s++) {
		/* TRN2u's 4 points (Table 28/V.92) */
		const f32 l1 = 0.4472136f, l3 = 1.3416408f;
		u32 r = v92_pf_rand(&st);
		f32 t = ((r & 1) ? -1 : 1) * ((r & 2) ? l3 : l1);
		u->dring[s & (V92_DR - 1)] = t;
		f64 x = gain * t;
		yhp = l.hp_hz > 0 ? b * (yhp + x - xprev) : x;
		xprev = x;
		ylp = a * ylp + (1 - a) * yhp;
		f64 y = ylp + l.noise * v92_pf_gauss(&st);
		u->buf[(u->eqL + s) & (V92_BUF - 1)] = v92_pf_codec(alaw, y);
	}
	return u;
}

/* FNV-1a over n bytes, on from h */
static inline uint64_t v92_pf_fnv(uint64_t h, const void *p, size_t n)
{
	const unsigned char *c = static_cast<const unsigned char *>(p);
	for (size_t i = 0; i < n; i++)
		h = (h ^ c[i]) * 0x100000001b3ull;
	return h;
}

/* the fingerprint of the design's result: the channel, the prefilter,
   the precoder, the delay, each rate's gap and mse, and the CPd */
static inline uint64_t v92_pf_print(const V92Up &u)
{
	uint64_t h = 0xcbf29ce484222325ull;
	h = v92_pf_fnv(h, u.ch, sizeof(u.ch));
	h = v92_pf_fnv(h, u.pf_w, sizeof(u.pf_w));
	h = v92_pf_fnv(h, u.pf_b, sizeof(u.pf_b));
	h = v92_pf_fnv(h, &u.pf_d, sizeof(u.pf_d));
	h = v92_pf_fnv(h, &u.pf_noise, sizeof(u.pf_noise));
	h = v92_pf_fnv(h, u.pf_gap, sizeof(u.pf_gap));
	h = v92_pf_fnv(h, u.pf_mseg, sizeof(u.pf_mseg));
	h = v92_pf_fnv(h, &u.cpd, sizeof(u.cpd));
	return h;
}

} // namespace dsp

#endif
