/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v92.cpp - ITU-T V.92 (11/2000) PCM upstream, the digital modem
 *
 *    After an INFO1a that asks for PCM upstream (Table 18) the two modems
 *    go through phase 3 (9.5) and phase 4 (9.6) of V.92; this runs them
 *    on the network's 8000 Hz samples, as V.91 does.
 *
 *    The analogue modem's signals are PAM symbols, one per sample.  The
 *    receiver finds Ru and Su by their period of 6 symbols (1333 Hz; Su
 *    may also have Sd's shape, mostly 4000 Hz) and their reversals, and
 *    the two TRN1u by their known scrambled sequence: the correlation with
 *    it is the channel's impulse response, and gives the symbol (and,
 *    for the second TRN1u, the data frame) alignment.  A decision
 *    feedback equalizer is fitted to TRN1u by least squares and follows
 *    the signal from then on by its decisions.
 *
 *    Our CPd hands the equalizer's feedback taps to the analogue modem's
 *    precoder: it picks, of the points of a class, the one that keeps its
 *    output least (a modulo precoder, so 1 / C(z) need not be stable),
 *    and the receiver is left with the feed forward taps and the points
 *    themselves.  A uniform modulus M on all 12 data frame intervals and
 *    one constellation of equally spaced points; the trellis code (64
 *    states) is decoded with a Viterbi decoder on the pairs of symbols.
 *
 *    The upstream rate comes from the fit's mean square error, with a
 *    margin (V92_MARGIN_CODED); a B1u that does not come through, or a
 *    failure before data, retrains to V.34 upstream.
 *
 *    The echo of our signal from the analogue modem's hybrid is the V.34
 *    pump's echo canceller's (dp_v34.cpp), trained while we send Sd to Jd
 *    and the analogue modem is silent.
 *
 */

#include <cinttypes>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>
#include <vector>

#include "dm_types.h"
#include "bits.h"
#include "env.h"
#include "dsp.h"
#include "simd.h"
#include "lsq.h"
#include "v92.h"

namespace dsp {

/* INFO1a's PCM upstream fields (Table 18/V.92), b one bit a byte: the
   filter sections, the coefficients in all and per section, MD's
   length and UINFO */
void V92Info1a::parse(const unsigned char *b)
{
	sections = field(b, 12, 2);
	ltot = 192 + 64 * field(b, 14, 2);
	lmax = 128 + 64 * field(b, 16, 2);
	md = field(b, 18, 7);
	uinfo = field(b, 25, 7);
}

/*
 *    sequences
 */

#define V92_TAPS        4       /* of each precoder and prefilter section */

/* zeros after n bits up to a multiple of fill (none for fill 0);
   returns the new count */
static s16 fill_to(unsigned char *b, s16 n, s16 fill)
{
	while (fill > 0 && n % fill)
		b[n++] = 0;
	return n;
}

/* CPd (Table 30/V.92) into b, one bit a byte: rate, trellis and ack, G
   as 4 G in Q0.16 (1 to 65535), the 12 moduli, the lengths and the
   coefficients of the 4 precoder and prefilter sections, the
   constellations and their points, the CRC; filled with zeros to a
   multiple of fill bits, returns the count */
s16 V92Cpd::build(unsigned char *b, s16 fill) const
{
	s32 n = 0;
	s16 i, j;
	s32 g4 = static_cast<s32>(lrint(4 * g * 65536));

	if (g4 > 65535)
		g4 = 65535;
	if (g4 < 1)
		g4 = 1;
	put_bits(b, &n, 0x1FFFF, 17);
	put_bits(b, &n, 0, 1);
	put_bits(b, &n, 0, 1);          /* CPd */
	put_bits(b, &n, 7, 3);          /* all three parts */
	put_bits(b, &n, drn, 5);
	put_bits(b, &n, trellis, 2);
	put_bits(b, &n, 0, 1);          /* E2u not extended */
	put_bits(b, &n, 0, 3);
	put_bits(b, &n, ack, 1);
	put_bits(b, &n, 0, 1);
	put_bits(b, &n, g4, 16);
	/* modulus encoder */
	for (i = 0; i < 12; i += 2) {
		put_bits(b, &n, 0, 1);
		put_bits(b, &n, M[i], 8);
		put_bits(b, &n, M[i + 1], 8);
	}
	/* precoder and prefilter */
	for (i = 0; i < 4; i++) {
		put_bits(b, &n, 0, 1);
		put_bits(b, &n, len[i], 9);
		put_bits(b, &n, 0, 7);
	}
	for (i = 0; i < 4; i++)
		for (j = 0; j < len[i]; j++) {
			put_bits(b, &n, 0, 1);
			put_bits(b, &n, static_cast<u16>(coef[i][j]),
				 16);
		}
	/* constellations */
	put_bits(b, &n, 0, 1);
	for (i = 0; i < 4; i++)
		put_bits(b, &n, con[i], 4);
	put_bits(b, &n, 0, 1);
	put_bits(b, &n, con[4], 4);
	put_bits(b, &n, con[5], 4);
	put_bits(b, &n, 0, 8);
	for (i = 0; i < 6; i += 2) {
		put_bits(b, &n, 0, 1);
		put_bits(b, &n, i < ncon ? lc[i] : 0, 8);
		put_bits(b, &n, i + 1 < ncon ? lc[i + 1] : 0, 8);
	}
	for (i = 0; i < ncon; i++)
		for (j = 0; j < lc[i]; j++) {
			put_bits(b, &n, 0, 1);
			put_bits(b, &n, pts[i][j], 16);
		}
	put_bits(b, &n, 0, 1);
	put_frame_crc(b, &n);
	put_bits(b, &n, 0, 1);
	return fill_to(b, n, fill);
}

/* SUVd (Table 31/V.92) into b, one bit a byte: no silent period asked
   for, ack in bit 33; filled to a multiple of fill bits, returns the
   count */
s16 v92_suv_build(unsigned char *b, s16 ack, s16 fill)
{
	s32 n = 0;
	put_bits(b, &n, 0x1FFFF, 17);
	put_bits(b, &n, 0, 1);
	put_bits(b, &n, 1, 1);          /* SUVd */
	put_bits(b, &n, 0, 13);
	put_bits(b, &n, 0, 1);          /* no silent period */
	put_bits(b, &n, ack, 1);
	put_bits(b, &n, 0, 1);
	put_frame_crc(b, &n);
	put_bits(b, &n, 0, 1);
	return fill_to(b, n, fill);
}

/* Table 12/V.90's alpha and beta, and the 17 bit blocks of N Ucodes */
static s16 dil_beta(const unsigned char *b)
{
	s16 lsp = field(b, 35, 7) + 1, ltp = field(b, 43, 7) + 1;
	return (lsp + 15) / 16 * 17 + (ltp + 15) / 16 * 17;
}

/* Ja's length up to the end of its CRC from its first n bits (N, LSP
   and LTP are in the first 50): the DIL, the rate mask; -1 before */
s16 v92_dil_length(const unsigned char *b, s16 n)
{
	if (n < 50)
		return -1;
	return 238 + dil_beta(b) + (field(b, 18, 8) + 1) / 2 * 17;
}

/* CPt or CPu of len bits (Table 23/V.92) into c: V.90's CP with a two
   bit type at bit 19 and drn from bit 21; the masks of the ncon
   constellations the frame intervals use.  -1 for a bad CRC */
s16 v92_cp_parse(V90Cp *c, const unsigned char *b, s16 len)
{
	static const s16 con_bit[6] = { 103, 107, 111, 115, 120, 124 };
	s16 i, j, k;

	if (!frame_crc_ok(b, len - 16))
		return -1;
	zero(*c);
	c->cp = field(b, 19, 2) == 1;
	c->drn = field(b, 21, 5);
	c->sr = field(b, 31, 2);
	c->ack = b[33];
	c->alaw = b[35];
	c->ld = field(b, 49, 2);
	c->a1 = static_cast<signed char>(field(b, 69, 8));
	c->a2 = static_cast<signed char>(field(b, 77, 8));
	c->b1 = static_cast<signed char>(field(b, 86, 8));
	c->b2 = static_cast<signed char>(field(b, 94, 8));
	for (i = 0; i < 6; i++) {
		c->con[i] = field(b, con_bit[i], 4);
		if (c->con[i] + 1 > c->ncon)
			c->ncon = c->con[i] + 1;
	}
	for (j = 0; j < c->ncon; j++)
		for (k = 0; k < 8; k++)
			for (i = 0; i < 16; i++)
				c->mask[j][16 * k + i] =
					b[136 + 136 * j + 17 * k + 1 + i];
	return 0;
}

/* see v92.h: V.90's descriptor up to its Ucodes (V90Dil::build), then
   the rate mask in two 16 bit fields after start bits, the CRC */
s16 v92_dil_build(unsigned char *b, const V90Dil &d, u32 up_mask)
{
	s32 n;

	/* to the end of the Ucodes: V.90's start bit, CRC and fill go */
	d.build(b);
	n = 188 + dil_beta(b) + (d.n + 1) / 2 * 17;
	put_bits(b, &n, up_mask & 0xFFFF, 16);
	put_bits(b, &n, 0, 1);
	put_bits(b, &n, (up_mask >> 16) & 7, 16);
	put_bits(b, &n, 0, 1);
	put_frame_crc(b, &n);
	put_bits(b, &n, 0, 1);
	return fill_to(b, n, 12);
}

/* CPt or CPu (type 0 or 1) in Table 23's form, filled to a multiple
   of fill bits */
static s16 cp_build(unsigned char *b, const V90Cp &cp, s16 type, s16 fill)
{
	static const s16 sbit[6] = { 0, 0, 0, 0, 1, 1 };
	s32 n = 0;
	s16 i, j, c;

	put_bits(b, &n, 0x1FFFF, 17);
	put_bits(b, &n, 0, 1);
	put_bits(b, &n, 0, 1);                  /* 18: CP */
	put_bits(b, &n, type, 2);
	put_bits(b, &n, cp.drn, 5);
	put_bits(b, &n, 0, 5);
	put_bits(b, &n, cp.sr, 2);
	put_bits(b, &n, cp.ack, 1);
	put_bits(b, &n, 0, 1);                  /* 34 */
	put_bits(b, &n, cp.alaw, 1);
	put_bits(b, &n, 0, 13);
	put_bits(b, &n, cp.ld, 2);
	put_bits(b, &n, 0, 1);                  /* 51 */
	put_bits(b, &n, 8192, 16);              /* TRN1d's rms ratio, 1 */
	put_bits(b, &n, 0, 1);                  /* 68 */
	put_bits(b, &n, cp.a1 & 0xFF, 8);
	put_bits(b, &n, cp.a2 & 0xFF, 8);
	put_bits(b, &n, 0, 1);                  /* 85 */
	put_bits(b, &n, cp.b1 & 0xFF, 8);
	put_bits(b, &n, cp.b2 & 0xFF, 8);
	for (i = 0; i < 6; i++) {
		/* a start bit at 102 and at 119 */
		if (i == 0 || (sbit[i] && !sbit[i - 1]))
			put_bits(b, &n, 0, 1);
		put_bits(b, &n, cp.con[i], 4);
	}
	put_bits(b, &n, 0, 1);                  /* 128: no codec ones */
	put_bits(b, &n, 0, 7);
	for (j = 0; j < cp.ncon; j++)
		for (c = 0; c < 8; c++) {
			put_bits(b, &n, 0, 1);
			for (i = 0; i < 16; i++)
				put_bits(b, &n, cp.mask[j][16 * c + i] != 0,
					 1);
		}
	put_bits(b, &n, 0, 1);
	put_frame_crc(b, &n);
	put_bits(b, &n, 0, 1);
	return fill_to(b, n, fill);
}

/* see v92.h */
s16 v92_cpt_build(unsigned char *b, const V90Cp &cp)
{
	return cp_build(b, cp, 0, 12);
}

/* see v92.h */
s16 v92_cpu_build(unsigned char *b, const V90Cp &cp, s16 fill)
{
	return cp_build(b, cp, 1, fill);
}

/* see v92.h */
s16 v92_suvu_build(unsigned char *b, s16 ack, s16 fill)
{
	s32 n = 0;
	put_bits(b, &n, 0x1FFFF, 17);
	put_bits(b, &n, 0, 1);
	put_bits(b, &n, 1, 1);          /* SUVu */
	put_bits(b, &n, 0, 7);
	put_bits(b, &n, 0, 1);          /* no wait for CPu */
	put_bits(b, &n, 16, 5);         /* no level measured */
	put_bits(b, &n, 0, 1);          /* no silent period */
	put_bits(b, &n, ack, 1);
	put_bits(b, &n, 0, 1);
	put_frame_crc(b, &n);
	put_bits(b, &n, 0, 1);
	return fill_to(b, n, fill);
}

/* see v92.h */
s16 v92_cpus_build(unsigned char *b, s16 drn, s16 ack, s16 fill)
{
	s32 n = 0;
	put_bits(b, &n, 0x1FFFF, 17);
	put_bits(b, &n, 0, 1);
	put_bits(b, &n, 0, 1);          /* CP */
	put_bits(b, &n, 2, 2);          /* CPus */
	put_bits(b, &n, drn, 5);
	put_bits(b, &n, 0, 7);
	put_bits(b, &n, ack, 1);
	put_bits(b, &n, 0, 1);
	put_frame_crc(b, &n);
	put_bits(b, &n, 0, 1);
	return fill_to(b, n, fill);
}

/* see v92.h: the header to bit 51, then the parts bits 19 to 21 say
   are there (V92Cpd::build()'s layout), a start bit, the CRC */
s32 v92_cpd_length(const unsigned char *b, s16 n)
{
	s32 p = 51, l;
	s16 i;

	if (n < 22)
		return 0;
	if (b[19])
		p += 102;
	if (b[20]) {
		if (n < p + 68)
			return 0;
		for (i = 0, l = 0; i < 4; i++)
			l += field(b, p + 1 + 17 * i, 9);
		p += 68 + 17 * l;
	}
	if (b[21]) {
		if (n < p + 85)
			return 0;
		for (i = 0, l = 0; i < 6; i++)
			l += field(b, p + 34 + 17 * (i / 2) + 1 + 8 * (i % 2), 8);
		p += 85 + 17 * l;
	}
	return p + 17;
}

/* see v92.h */
s16 V92Cpd::parse(const unsigned char *b, s16 nb)
{
	s16 p = 51, i, j;
	s32 g4;

	if (nb < 68 || !frame_crc_ok(b, nb - 16) || b[18])
		return -1;
	reinit(*this);
	drn = field(b, 22, 5);
	trellis = field(b, 27, 2);
	e2u_extend = b[29];
	ack = b[33];
	g4 = field(b, 35, 16);
	g = g4 / 65536.0 / 4;
	for (i = 0; i < 12; i++)
		M[i] = 1;
	if (b[19]) {
		for (i = 0; i < 12; i++)
			M[i] = field(b, p + 1 + 17 * (i / 2) + 8 * (i % 2), 8);
		p += 102;
	}
	if (b[20]) {
		for (i = 0; i < 4; i++) {
			len[i] = field(b, p + 1 + 17 * i, 9);
			if (len[i] > V92_PMAX)
				return -1;
		}
		p += 68;
		for (i = 0; i < 4; i++)
			for (j = 0; j < len[i]; j++, p += 17)
				coef[i][j] = static_cast<s16>(
					field(b, p + 1, 16));
	}
	if (b[21]) {
		for (i = 0; i < 4; i++)
			con[i] = field(b, p + 1 + 4 * i, 4);
		con[4] = field(b, p + 18, 4);
		con[5] = field(b, p + 22, 4);
		for (i = 0; i < 6; i++) {
			lc[i] = field(b, p + 34 + 17 * (i / 2) + 1 + 8 * (i % 2),
				      8);
			if (lc[i] > V92_LC_MAX)
				return -1;
			if (lc[i])
				ncon = i + 1;
		}
		p += 85;
		for (i = 0; i < ncon; i++)
			for (j = 0; j < lc[i]; j++, p += 17)
				pts[i][j] = field(b, p + 1, 16);
		for (i = 0; i < 6; i++)
			if (con[i] >= ncon)
				return -1;
	}
	return 0;
}

/*
 *    receiver
 */

#define TRN_NC          1024    /* symbols correlated */
#define TRN_NT          1536    /* symbols of the least squares fit */
#define TONE_MIN_E      6e4f    /* a block of 6 samples: -34 dBm0 */

/* test (DSP_V92_LOSE_E2U): the E2u was lost one time already */
static bool e2u_lost;

static signed char trn_ref[TRN_NT];

/* TRN1u: scrambled ones from a cleared scrambler, 0 positive */
static void trn_ref_make()
{
	u32 r = 0;
	s16 m;
	for (m = 0; m < TRN_NT; m++)
		trn_ref[m] = scramble(&r, SCR_GPA, 1) ? -1 : 1;
}

/* trn_ref, once for all calls (which may run in their own threads) */
static void trn_ref_init()
{
	static std::once_flag once;
	std::call_once(once, trn_ref_make);
}

/* received sample i, from the ring of V92_BUF */
static inline f32 at(const f32 *buf, s32 i)
{
	return buf[i & (V92_BUF - 1)];
}

/* the least squares fit: A w = v, A of dim x dim, in place */
static s16 solve(f64 *A, f64 *v, f64 *w, s16 dim)
{
	s16 i, j, k;
	for (i = 0; i < dim; i++) {
		s16 p = i;
		for (k = i + 1; k < dim; k++)
			if (fabs(A[k * dim + i]) > fabs(A[p * dim + i]))
				p = k;
		if (fabs(A[p * dim + i]) < 1e-12)
			return -1;
		if (p != i) {
			for (j = 0; j < dim; j++) {
				f64 t = A[i * dim + j];
				A[i * dim + j] = A[p * dim + j];
				A[p * dim + j] = t;
			}
			f64 t = v[i];
			v[i] = v[p];
			v[p] = t;
		}
		for (k = i + 1; k < dim; k++) {
			f64 m = A[k * dim + i] / A[i * dim + i];
			if (m == 0)
				continue;
			for (j = i; j < dim; j++)
				A[k * dim + j] -= m * A[i * dim + j];
			v[k] -= m * v[i];
		}
	}
	for (i = dim - 1; i >= 0; i--) {
		f64 s = v[i];
		for (j = i + 1; j < dim; j++)
			s -= A[i * dim + j] * w[j];
		w[i] = s / A[i * dim + i];
	}
	return 0;
}

/* TRN1u from about start on: find its first symbol in [lo, hi] by the
   correlation with the known sequence, and fit the equalizer */
s16 V92Up::train(s32 start, s16 lo, s16 hi)
{
	/* (on the heap: per call, as calls run in their own threads,
	   and too big for small thread stacks) */
	std::vector<f64> Av(V92_EQ_N * V92_EQ_N);
	f64 *A = Av.data();
	f64 v[V92_EQ_N], w[V92_EQ_N], phi[V92_EQ_N], e2 = 0;
	f64 best = 0, c0 = 0;
	s16 l, bl = lo, m, s, i, j;

	for (l = lo; l <= hi; l++) {
		f64 c = 0;
		for (m = 0; m < TRN_NC; m++)
			c += at(buf, start + l + m) * trn_ref[m];
		if (fabs(c) > fabs(best)) {
			best = c;
			bl = l;
		}
	}
	for (m = 0; m < TRN_NC; m++)
		c0 += at(buf, start + bl + m) * at(buf, start + bl + m);
	eqL = start + bl;
	DSP_DBG("v92: TRN1u at %+d (of %d..%d): main tap %.0f, %.0f%% of "
		"the power\n", bl, lo, hi, best / TRN_NC,
		100 * best * best / (TRN_NC * c0 + 1));
	std::fill_n(A, Av.size(), 0);
	zero(v);
	for (s = 40; s < TRN_NT; s++) {
		s32 base = eqL + s - V92_EQ_PRE;
		for (i = 0; i < V92_EQ_F; i++)
			phi[i] = at(buf, base + i);
		for (j = 0; j < V92_EQ_B; j++)
			phi[V92_EQ_F + j] = -trn_ref[s - 1 - j];
		for (i = 0; i < V92_EQ_N; i++) {
			for (j = 0; j < V92_EQ_N; j++)
				A[i * V92_EQ_N + j] += phi[i] * phi[j];
			v[i] += phi[i] * trn_ref[s];
		}
	}
	/* a little ridge, by column: the feedback columns are of +-1,
	   the others of samples */
	for (i = 0; i < V92_EQ_N; i++)
		A[i * V92_EQ_N + i] *= 1 + 1e-6;
	if (solve(A, v, w, V92_EQ_N)) {
		DSP_DBG("v92: no equalizer\n");
		return -1;
	}
	for (i = 0; i < V92_EQ_F; i++)
		f[i] = w[i];
	for (j = 0; j < V92_EQ_B; j++)
		b[j] = w[V92_EQ_F + j];
	for (s = 40; s < TRN_NT; s++) {
		f64 y = 0;
		s32 base = eqL + s - V92_EQ_PRE;
		for (i = 0; i < V92_EQ_F; i++)
			y += f[i] * at(buf, base + i);
		for (j = 0; j < V92_EQ_B; j++)
			y -= b[j] * trn_ref[s - 1 - j];
		e2 += (trn_ref[s] - y) * (trn_ref[s] - y);
	}
	mse_trn = static_cast<f32>(e2 / (TRN_NT - 40));
	DSP_DBG("v92: equalizer fitted, mse %.5f (%.1f dB)\n", mse_trn,
		-10 * log10f(mse_trn + 1e-9f));
	/* on from the end of the fit, with its decisions */
	for (j = 0; j < V92_EQ_B; j++)
		dh[j] = trn_ref[TRN_NT - 1 - j];
	sym = TRN_NT;
	last_d = trn_ref[TRN_NT - 1] < 0;
	dscr = 0;
	for (s = TRN_NT - 24; s < TRN_NT; s++) {
		s16 d = trn_ref[s] < 0;
		descramble(&dscr, SCR_GPA, d ^ (trn_ref[s - 1] < 0));
	}
	mse = mse_trn;
	trained = 1;
	return 0;
}

/* the equalizer's output for symbol s: the feed forward taps on the
   samples around eqL + s less the feedback of the past decisions; with
   the prefilter the few taps at the delay on the samples less what is
   left of the symbols before B1u, where the analogue modem's
   transmitter starts anew (pf_rst) and the design for the slip comes
   in (pf_new_at) */
f32 V92Up::equalize(s32 s)
{
	s32 base = eqL + s - V92_EQ_PRE;
	f64 y = 0;
	s16 i;

	if (pf_on) {
		if (s == pf_rst)
			pf_reset(s);
		if (s == pf_new_at && pf_new) {
			/* the design for the slip, from B1u on */
			pf_rx_take();
			pf_new = 0;
			DSP_DBG("v92: the new prefilter and precoder at symbol "
				"%" PRId32 "\n", s);
		}
		/* the point: the level at the delay, through the few taps
		   that follow the timing */
		for (i = 0; i < V92_PF_F; i++)
			y += pf_f[i] * pf_sample(s + pf_d + i - V92_PF_F / 2);
		return static_cast<f32>(y);
	}
	for (i = 0; i < V92_EQ_F; i++)
		y += f[i] * at(buf, base + i);
	for (i = 0; i < V92_EQ_B; i++)
		y -= b[i] * dh[i];
	return static_cast<f32>(y);
}

/* LMS on symbol s's taps, err the decision less the output, mu the step
   (over the received power for the feed forward taps); the feedback
   taps too unless the precoder has them (b_frozen).  The caller then
   pushes the decision into the feedback */
void V92Up::adapt(s32 s, f32 err, f32 mu)
{
	s32 base = eqL + s - V92_EQ_PRE;
	f64 ge;
	s16 i;

	/* the step times the error, in f64 once per symbol: the f64 taps
	   take each product, and the loops then do one multiply a tap */
	if (pf_on) {
		ge = static_cast<f64>(mu) / (V92_PF_F * pr + 1) * err;
		for (i = 0; i < V92_PF_F; i++)
			pf_f[i] += ge * pf_sample(s + pf_d + i - V92_PF_F / 2);
		return;
	}
	ge = static_cast<f64>(mu) / (V92_EQ_F * pr + 1) * err;
	for (i = 0; i < V92_EQ_F; i++)
		f[i] += ge * at(buf, base + i);
	if (!b_frozen) {
		ge = static_cast<f64>(mu) / V92_EQ_B * err;
		for (i = 0; i < V92_EQ_B; i++)
			b[i] -= ge * dh[i];
	}
}

/* t into the past decisions, newest first */
static void push(f32 *dh, f32 t)
{
	std::copy_backward(dh, dh + (V92_EQ_B - 1), dh + V92_EQ_B);
	dh[0] = t;
}

/* the period 6 tones (Ru, Su): a sliding DFT of 12 samples at 1333 Hz,
   and their phase reversals in the gap between two of its windows */
#define TONE_W          12
#define TONE_GAP        6

/* sample x (sample n) through the tone detector: tone_n counts the
   samples with the tone; Ru's reversal moves rx to MD or TRN1u (in a
   renegotiation to the wait for TRN2u), and Su's, Su-bar's and the
   second Su's (revs) to the second TRN1u */
void V92Up::tone_sample(f32 x)
{
	static const f32 c6[6] = { 1, 0.5f, -0.5f, -1, -0.5f, 0.5f };
	static const f32 s6[6] = { 0, -0.8660254f, -0.8660254f, 0,
				     0.8660254f, 0.8660254f };
	s16 k = static_cast<s16>(n % 6), j, coh, h = static_cast<s16>(n & 31);
	cplx bb = cplx_make(0, 0);
	f32 e = 0, r = 0, d;

	th[n & 31] = x;
	for (j = 0; j < TONE_W; j++) {
		f32 v = th[(n - j) & 31], u = v - th[(n - j - 6) & 31];
		s16 kk = (k - j + 12) % 6;
		bb.re += v * c6[kk];
		bb.im += v * s6[kk];
		e += v * v;
		r += u * u;
	}
	tbh[h] = bb;
	/* |B|^2 is E W / 2 for a sine of period 6.  Su may be Sd's shape
	   instead, its energy mostly at 4000 Hz (the HSF modem's Su,
	   Su-bar and the start of the Su after it, before it goes on at a
	   lower level with a sine): while we send Jd (when Su comes), any
	   signal of period 6 with some of its energy at 1333 Hz is one */
	coh = e > TONE_MIN_E * 2 && (cplx_pow(bb) > 0.6f * e * TONE_W / 2 ||
		(tx.seg == V90_JD && r < 0.02f * e &&
		 cplx_pow(bb) > 0.08f * e * TONE_W / 2));
	tcoh[h] = static_cast<unsigned char>(coh);
	if (coh) {
		tone_n++;
		tone_miss = 0;
	} else if (++tone_miss > 12)
		tone_n = 0;
	if (rev_hold > 0)
		rev_hold--;
	/* Su, Su-bar, Su: the HSF modem's Su-bar is 24 symbols, too short
	   for the windows and the gap between them (its two reversals would
	   be one); each period against Su's phase instead */
	if (rx == V92R_SU || rx == V92R_SUBAR || rx == V92R_SU2) {
		cplx b6 = cplx_make(0, 0);
		f32 e6 = 0;
		for (j = 0; j < 6; j++) {
			f32 v = th[(n - j) & 31];
			s16 kk = (k - j + 12) % 6;
			b6.re += v * c6[kk];
			b6.im += v * s6[kk];
			e6 += v * v;
		}
		d = e6 > TONE_MIN_E && cplx_pow(b6) > 0.04f * e6 * 3 ?
			(b6.re * su_ref.re + b6.im * su_ref.im) /
			sqrtf(cplx_pow(b6) * cplx_pow(su_ref) + 1e-9f) : 0;
		if (rx == V92R_SUBAR)
			su_back = d > 0.5f ? su_back + 1 : 0;
		else
			su_back = d < -0.7f ? su_back + 1 : 0;
		if (rx == V92R_SU && su_back >= 6) {
			revs = 1;
			rx = V92R_SUBAR;
			rev_at = n - 8;
			DSP_DBG("v92: Su reversal at %" PRId32 "\n", rev_at);
		} else if (rx == V92R_SUBAR && su_back >= TONE_W) {
			revs = 2;
			rx = V92R_SU2;
			rev_at = n - TONE_W - 2;
			/* the Su after it may be at another phase */
			su_ref = b6;
			DSP_DBG("v92: Su-bar reversal at %" PRId32 "\n",
				rev_at);
		} else if (rx == V92R_SU2 && su_back >= 6) {
			/* after our Jp: Su-bar of 24 symbols, then TRN1u */
			revs = 3;
			rx = V92R_TRN1B;
			rev_at = n - 8;
			t0 = rev_at + 24;
			DSP_DBG("v92: Su reversal after Jp at %" PRId32 "\n",
				rev_at);
		} else
			return;
		/* the windows' view of them is not another */
		su_back = 0;
		rev_n = 0;
		rev_hold = 48;
		return;
	}
	/* a reversal between the windows */
	d = 0;
	if (coh && tcoh[(n - TONE_W - TONE_GAP) & 31]) {
		cplx o = tbh[(n - TONE_W - TONE_GAP) & 31];
		d = (bb.re * o.re + bb.im * o.im) /
			sqrtf(cplx_pow(bb) * cplx_pow(o) + 1e-9f);
	}
	if (d < -0.7f && !rev_hold) {
		if (!rev_n || d < rev_min) {
			rev_min = d;
			rev_cand = n - TONE_W - TONE_GAP / 2 + 1;
		}
		rev_n++;
		return;
	}
	if (!rev_n)
		return;
	/* the most reversed one */
	rev_n = 0;
	rev_hold = 12;
	rev_at = rev_cand;
	switch (rx) {
	case V92R_RU:
		if (tone_n < 150)
			break;
		DSP_DBG("v92: Ru reversal at %" PRId32 "\n", rev_at);
		if (ia.md && !md_done) {
			/* MD, then Ru again */
			md_done = 1;
			rx = V92R_MD;
			t0 = rev_at + 24 + ia.md * 276L;
			break;
		}
		t0 = rev_at + 24;
		rx = V92R_TRN1;
		break;
	case V92R_RN_RU:
		if (tone_n < 150)
			break;
		{
			/* Ru starts on a data frame boundary, Ru-bar 384
			   symbols later, TRN2u 24 after it */
			s32 r = rev_at - eqL;
			rn_trn = (r + 6) / 12 * 12 + 24;
			rx = V92R_RN_WAIT;
			DSP_DBG("v92: Ru-bar at symbol %" PRId32 ", TRN2u at "
				"%" PRId32 "\n", r, rn_trn);
		}
		break;
	default:
		break;
	}
}

/* a received sample: into buf, through the tone detectors (Ru, Su and
   tone A), the receiver's steps by sample (MD, the fits to the two
   TRN1u, Su after the quiet), Ru in data mode for a renegotiation,
   then every symbol whose samples are all in through the equalizer */
void V92Up::rx_sample(f32 x)
{
	buf[n & (V92_BUF - 1)] = x;
	pr += 0.002f * (x * x - pr);
	tone_sample(x);
	/* tone A: the analogue modem retrains (9.7.1.2) */
	ta_e += x * x;
	if (ta_g.run(x)) {
		f32 e = ta_e / 64;
		ta_e = 0;
		ta_blocks = e > TONE_MIN_E / 6 && ta_g.power > 0.6f * e ?
			ta_blocks + 1 : 0;
	}
	switch (rx) {
	case V92R_MD:
		if (n >= t0) {
			tone_n = rev_n = 0;
			rx = V92R_RU;
		}
		break;
	case V92R_TRN1:
		if (!trained && n >= t0 + 64 + TRN_NT + V92_EQ_F + 8) {
			if (train(t0, -16, 64))
				rx = V92R_QUIET;
			else
				rx = V92R_JA;
		}
		break;
	case V92R_QUIET:
		/* (the analogue modem sends Su once it has heard our Jd:
		   before, a tone is the echo of our own Sd).  Su is 144T
		   before Su-bar, but the Broadcom modem's is 96: its phase
		   from its first 48 */
		if (tone_n >= 48 &&
		    !(tx.seg >= V90_SD && tx.seg <= V90_TRN1D)) {
			DSP_DBG("v92: Su at %" PRId32 "\n", n);
			su_ref = tbh[n & 31];
			su_back = 0;
			rx = V92R_SU;
		}
		break;
	case V92R_TRN1B:
		/* Su-bar may last until our Jp' is heard */
		if (!trained && n >= t0 + 1200 + TRN_NT + V92_EQ_F + 8) {
			if (train(t0, -16, 1200))
				rx = V92R_QUIET;
			else {
				rx = V92R_CPT;
				fr.init(SyncFrames::CP92);
				frame_zero = 0;
			}
		}
		break;
	default:
		break;
	}
	/* the analogue modem's Ru in data mode: a rate renegotiation */
	if (rx == V92R_DATA && tone_n >= 150)
		rn_rx_start();
	if (trained)
		while (eqL + sym + V92_EQ_F - V92_EQ_PRE - 1 <= n) {
			symbol(equalize(sym));
			sym++;
			if (!trained)
				break;
		}
}

/* a bit of 2 point signals: differential, scrambled */
void V92Up::bit2(s16 d)
{
	s16 c = d ^ last_d;
	last_d = d;
	frame_bits(descramble(&dscr, SCR_GPA, c));
}

/* the frames in the decoded bits */
void V92Up::frame_bits(s16 bit)
{
	s16 r = fr.bit(bit);

	if (!bit)
		frame_zero++;
	if (r == SyncFrames::BAD_CRC)
		DSP_DBG("v92: frame with a bad CRC (%d bits) at symbol "
			"%" PRId32 "\n", fr.len, sym);
	if (r != SyncFrames::GOOD)
		return;
	if (rx == V92R_JA) {
		s16 beta = dil_beta(fr.b), nn = field(fr.b, 18, 8);
		s16 o = 188 + beta + (nn + 1) / 2 * 17;
		if (dil.parse(fr.b, fr.len))
			return;
		up_mask = static_cast<u16>(field(fr.b, o, 16)) |
			static_cast<u32>(field(fr.b, o + 17, 3)) << 16;
		got_ja = 1;
		DSP_DBG("v92: Ja: DIL N %d, LSP %d, LTP %d, rates "
			"%05" PRIx32 "\n", dil.n, dil.lsp, dil.ltp, up_mask);
		/* the analogue modem stops Ja when it hears Sd */
		trained = 0;
		rx = V92R_QUIET;
		tone_n = rev_n = 0;
		return;
	}
	if (rx == V92R_CPT && !fr.b[18] && !field(fr.b, 19, 2)) {
		/* (its fill to the data frame's end may be all zeros, with
		   the CRC's last bit: E1u is after it) */
		cpt_sym = sym;
		if (!got_cpt) {
			if (v92_cp_parse(&cpt, fr.b, fr.len))
				return;
			got_cpt = 1;
			DSP_DBG("v92: CPt at symbol %" PRId32 ": drn %d, %d "
				"constellations\n", sym, cpt.drn, cpt.ncon);
		}
		return;
	}
	if (rx == V92R_TRN2 || fpe_rx == 3) {
		/* (E2u is after it: its fill may be zeros to the frame's
		   end) */
		seq_sym = sym;
		if (fr.b[18]) {
			/* SUVu */
			if (!got_suvu)
				DSP_DBG("v92: SUVu at symbol %" PRId32 "\n",
					sym);
			got_suvu = 1;
			if (fr.b[32] && rn && !rn_silence &&
			    !rn_wait_suv2) {
				rn_silence = 1;
				DSP_DBG("v92: SUVu asks for silence\n");
			}
			if (!fr.b[32] && rn_wait_suv2 && !rn_suv2) {
				rn_suv2 = 1;
				DSP_DBG("v92: SUVu after the silence at "
					"symbol %" PRId32 "\n", sym);
			}
			if (fr.b[33] && !got_ack) {
				got_ack = 1;
				DSP_DBG("v92: SUVu' at symbol %" PRId32 "\n",
					sym);
			}
		} else if (field(fr.b, 19, 2) == 1) {
			V90Cp c;
			if (v92_cp_parse(&c, fr.b, fr.len))
				return;
			/* our encoder can't use it: no CPu */
			if (!c.usable(c.drn + 20, 6 - c.sr)) {
				DSP_DBG("v92: CPu with constellations that "
					"can't carry drn %d\n", c.drn);
				return;
			}
			if (!got_cpu || c.drn != cpu.drn ||
			    memcmp(c.mask, cpu.mask, sizeof(c.mask))) {
				s16 pts = 0;
				for (s16 k = 0; k < 128; k++)
					pts += c.mask[0][k];
				DSP_DBG("v92: CPu at symbol %" PRId32 ": "
					"drn %d, Sr %d, ld %d, %d "
					"constellations (%d points)\n", sym,
					c.drn, c.sr, c.ld, c.ncon, pts);
			}
			cpu = c;
			got_cpu = 1;
			if (c.ack && !got_ack) {
				got_ack = 1;
				DSP_DBG("v92: CPu' at symbol %" PRId32 "\n",
					sym);
			}
		} else if (field(fr.b, 19, 2) == 2) {
			/* CPus: the digital modem's parameters as they are
			   (none yet: nothing to keep) */
			if (!cpu.usable(cpu.drn + 20, 6 - cpu.sr))
				return;
			if (!got_cpu)
				DSP_DBG("v92: CPus at symbol %" PRId32 "\n",
					sym);
			got_cpu = 1;
			if (fr.b[33] && !got_ack) {
				got_ack = 1;
				DSP_DBG("v92: CPus' at symbol %" PRId32 "\n",
					sym);
			}
		}
	}
}

/* the 4 points of TRN2u (Table 28): sign, differential, and magnitude;
   which of the two bits goes first is found on TRN2u's ones */
void V92Up::bits4(s16 s, s16 m)
{
	s16 k, c = s ^ last_d, a, bb;

	last_d = s;
	for (k = 0; k < 2; k++) {
		a = k ? m : c;
		bb = k ? c : m;
		a = descramble(&dscr2[k], SCR_GPA, a);
		bb = descramble(&dscr2[k], SCR_GPA, bb);
		ones2[k] += (a & bb) ? 1 : -1;
		if (k == order) {
			frame_bits(a);
			frame_bits(bb);
		}
	}
}

/* an equalized symbol y (sym) by the receiver's state: 2 points with
   differential decoding (Ja, CPt, E1u), the 4 points of TRN2u, SUVu,
   CPu and E2u (Table 28/V.92), the data mode, or Ru and Ru-bar of a
   renegotiation until TRN2u (rn_trn).  E1u and E2u move it on, E2u
   with the prefilter's receiver set up */
void V92Up::symbol(f32 y)
{
	f32 t, err;
	s16 d, i = static_cast<s16>(sym % 12);

	switch (rx) {
	case V92R_JA:
	case V92R_CPT:
		d = y < 0;
		t = d ? -1.0f : 1.0f;
		err = t - y;
		mse += 0.005 * (err * err - mse);
		adapt(sym, err, 0.002f);
		push(dh, t);
		dring[sym & (V92_DR - 1)] = t;
		if (i == 0)
			frame_zero = 0;
		bit2(d);
		if (rx == V92R_CPT && i == 11) {
			/* E1u: a data frame of zeros after CPt */
			if (got_cpt && frame_zero == 12 && !fr.n &&
			    sym - 11 > cpt_sym) {
				got_e1u = 1;
				DSP_DBG("v92: E1u at symbol %" PRId32 ", mse "
					"%.4f\n", sym, mse);
				rx = V92R_TRN2;
				e2u_sym = sym;
				fr.init(SyncFrames::CP92);
				dscr2[0] = dscr2[1] = 0;
				ones2[0] = ones2[1] = 0;
				order = 0;
			}
		}
		if ((sym & 1023) == 0)
			DSP_TRACE("v92: symbol %" PRId32 " mse %.4f\n", sym,
				  mse);
		break;
	case V92R_TRN2: {
		const f32 l1 = 0.4472136f, l3 = 1.3416408f;
		s16 s = y < 0, m = fabsf(y) > 2 * l1;
		t = (s ? -1 : 1) * (m ? l3 : l1);
		err = t - y;
		mse += 0.005 * (err * err - mse);
		adapt(sym, err, 0.002f);
		push(dh, t);
		dring[sym & (V92_DR - 1)] = t;
		if (i == 0)
			frame_zero = 0;
		bits4(s, m);
		if (sym - e2u_sym == 240) {
			order = ones2[1] > ones2[0];
			DSP_DBG("v92: TRN2u, %s bit first (%" PRId32 " "
				"%" PRId32 "), mse %.4f\n",
				order ? "magnitude" : "sign", ones2[0],
				ones2[1], mse);
		}
		/* E2u: a data frame of zeros, once the analogue modem has
		   acknowledged our CPd */
		if (rn_wait_suv2) {
			/* in the silent period: until SUVu with bit 32
			   clear */
		} else if (i == 11 && got_ack && frame_zero == 24 && !fr.n &&
		    sym - 11 > seq_sym && rn_silence) {
			/* the silent period: TRN2u, then SUVu with bit 32
			   clear (9.8.1.1.4) */
			got_e2u = 1;
			rn_wait_suv2 = 1;
			e2u_sym = sym;
			fr.init(SyncFrames::CP92);
			DSP_DBG("v92: E2u before the silence at symbol "
				"%" PRId32 "\n", sym);
		} else if (i == 11 && got_ack && frame_zero == 24 && !fr.n &&
			   sym - 11 > seq_sym) {
			got_e2u = 1;
			DSP_DBG("v92: E2u at symbol %" PRId32 "\n", sym);
			rx = V92R_DATA;
			/* with the prefilter: the points at the delay, from
			   B1u on */
			if (pf) {
				s16 ahead = V92_EQ_F - V92_EQ_PRE - 1;
				pf_on = 1;
				pf_eqL = eqL;
				pf_s0 = sym + 1;
				/* the taps reach V92_PF_F / 2 past the delay */
				if (pf_d + V92_PF_F / 2 > ahead)
					eqL += pf_d + V92_PF_F / 2 - ahead;
				pf_rx_take();
				zero(pf_xr);
				pf_rst = -1;
				dmse_g = 0;
			}
			dscr = 0;
			dprev = 0;
			dframes = derrs = 0;
			dsn = ddn = 0;
			neg_step = ns_n = pq_on = 0;
			ns_odd = ns_even = pq_eq = pq_ed = 0;
			zero(pq_x);
			zero(pq_xr);
			pq_xs0 = 0;
			pq_xok = 1;
			fpe_rx = fpe_sw = 0;
			dmse = 0;
			vi = 0;
			vit.init(0);
		}
		break;
	}
	case V92R_DATA:
		data_symbol(y);
		break;
	case V92R_RN_WAIT:
		if (sym >= rn_trn) {
			/* TRN2u: phase 4 again (with decision feedback: no
			   precoding until B1u) */
			DSP_DBG("v92: TRN2u (renegotiation) at symbol "
				"%" PRId32 "\n", sym);
			rx = V92R_TRN2;
			rn_rxd = 1;
			e2u_sym = sym;
			fr.init(SyncFrames::CP92);
			dscr2[0] = dscr2[1] = 0;
			ones2[0] = ones2[1] = 0;
			got_suvu = got_cpu = got_ack = got_e2u = 0;
			frame_zero = 0;
			symbol(y);
			break;
		}
		/* fall through */
	case V92R_RN_RU:
		/* Ru and Ru-bar: 2 points, past the precoder */
		d = y < 0;
		t = d ? -1.0f : 1.0f;
		push(dh, t);
		dring[sym & (V92_DR - 1)] = t;
		last_d = d;
		break;
	default:
		break;
	}
}

/* the analogue modem's Ru in data mode (9.8.1.2/V.92) */
void V92Up::rn_rx_start()
{
	DSP_DBG("v92: Ru at symbol %" PRId32 ": rate renegotiation\n", sym);
	rx = V92R_RN_RU;
	b_frozen = 0;
	if (pf_on) {
		pf_on = 0;
		eqL = pf_eqL;
	}
	if (!rn) {
		rn = 1;
		rn_at = n;
	}
	/* in the middle of a fast parameter exchange (the original library
	   gives ours up so when it cannot read our CPd): phase 4 again
	   instead, its CPd from TRN2u */
	if (fpe) {
		DSP_DBG("v92: the fast parameter exchange given up\n");
		fpe = fpe_rf = fpe_req = fpe_slip = fpe_tx_init = 0;
		fpe_rx = fpe_sw = fpe_early = 0;
		pf_new = 0;
	}
	tone_n = 0;
	rev_n = 0;
}

/* our Rd and phase 4 again: TRN2d, SUVd, CPd, Ed, B1d */
void V92Up::rn_tx_start()
{
	DSP_DBG("v92: Rd\n");
	tx.rd_req = 1;
	rn_sent = 1;
	if (!rn) {
		rn = 1;
		rn_at = n;
	}
	fmode = PCM_TRN;
	fcount = 0;
	rn_tx_init = 1;
	ack_sent = 0;
	cpd_sent = 0;
	cpd_new = 1;
	tstep = 8;
	/* the analogue modem's SUVu, CPu and E2u of this one are to come */
	if (rx == V92R_DATA || rx == V92R_RN_RU || rx == V92R_RN_WAIT)
		got_suvu = got_cpu = got_ack = got_e2u = 0;
	rn_rxd = 0;
}

/* a fast parameter exchange (9.9/V.92), ours or in answer to RM, RM':
   Rf, Rf-bar, then SUVd, CPd, SUVd', Ed and B1d in the data mode
   modulation, from cleared scrambler, signs and shaping filter */
void V92Up::fpe_tx_start()
{
	DSP_DBG("v92: Rf\n");
	tx.rf_req = 1;
	fpe = fpe_rf = 1;
	fpe_at = n;
	fpe_req = 0;
	rn_rxd = 0;
	if (!rn) {
		rn = 1;
		rn_at = n;
	}
	/* (should the design fail, its CPd has the coefficients we have) */
	if (fpe_slip)
		pf_slip_design();
	fpe_design(fpe_drn);
	fpe_drn = 0;
	fpe_tx_init = 1;
	fmode = PCM_SEQ;
	fcount = 0;
	ack_sent = cpd_sent = 0;
	if (fpe_rx < 3)
		got_suvu = got_cpu = got_ack = got_e2u = 0;
	make_seq(0, 0);
	tstep = 8;
}

/* the CPd of a fast parameter exchange: the precoder stays, the rate
   comes from the data mode mse (drn: that one, a test; up: the step
   up below, the CPd as it is if that rate's points don't fit) */
void V92Up::fpe_design(s16 drn, bool up)
{
	/* (the signal has unit power, as in the training's fit) */
	f64 e2 = dmse, sb = 0, msa = 0;
	s16 d, M = 8, lc = 0, j, k;

	if (pf && fpe_slip) {
		/* the design for the slip: its prefilter and precoder at
		   the rate and points we have (a change of little more than
		   a percent: as many points, the power and the trellis
		   frame's classes as before) */
		cpd_fpe = cpd;
		for (j = 0; j < V92_PF_B; j++)
			cpd_fpe.coef[1][j] = pf_p1[j];
		for (j = 0; j < V92_PF_W; j++)
			cpd_fpe.coef[2][j] = pf_z2[j];
		cpd_fpe.g = pf_g;
		cpd_fpe.ack = 0;
		DSP_DBG("v92: FPE CPd: %" PRId32 " bit/s, the prefilter for "
			"the slip\n", (cpd.drn + 17) * INT32_C(8000) / 6);
		return;
	}
	if (pf) {
		/* the prefilter and precoder stay: the next rate up, if the
		   design has it (or the one asked for) */
		d = drn ? drn : cpd.drn + 1;
		if (d > (drn ? 19 : V92_DRN_MAX) ||
		    (up_mask && !((up_mask >> (d - 1)) & 1)) ||
		    !pf_rate(d))
			d = cpd.drn;
		/* the analogue modem sends SUVu', E2u and FB1u on the new
		   points already, with the old moduli: the points of a
		   lower rate (further apart) would take its signal beyond
		   its power, and the old moduli need as many as before (on
		   the trellis frame's 4th symbol it has no point for a
		   class beyond them). Not down, then (a renegotiation) */
		if (d < cpd.drn) {
			DSP_DBG("v92: FPE: with the prefilter not down: at "
				"%" PRId32 " bit/s\n",
				(cpd.drn + 17) * INT32_C(8000) / 6);
			d = cpd.drn;
		}
		cpd_fpe = cpd;
		cpd_fpe.ack = 0;
		/* at the rate we have: the CPd as it is (the points stay,
		   as the slip's design keeps them; pf_gap[] has the gap
		   for the precoder of the first design, not this one) */
		if (d == cpd.drn) {
			DSP_DBG("v92: FPE CPd: as it is (%" PRId32 " bit/s)\n",
				(d + 17) * INT32_C(8000) / 6);
			return;
		}
		/* up: pf_rate(d) has just found its gap */
		s16 gap = pf_cpd(&cpd_fpe, d);
		if (gap < 0) {
			DSP_DBG("v92: FPE CPd: as it is (%" PRId32 " bit/s: "
				"the points don't fit)\n",
				(d + 17) * INT32_C(8000) / 6);
			return;
		}
		DSP_DBG("v92: FPE CPd: %" PRId32 " bit/s, M %d, %d points "
			"(gap %d)\n", (d + 17) * INT32_C(8000) / 6,
			cpd_fpe.M[0], 2 * cpd_fpe.lc[0], gap);
		return;
	}

	if (b_frozen)
		for (j = 0; j < cpd.len[1]; j++)
			sb += fabs(static_cast<f64>(cpd.coef[1][j])) /
			      16384.0;
	for (d = 19; d >= 1; d--) {
		s16 K = 2 * (d + 17);
		f64 ms0 = 0, ms3;
		if (up_mask && !((up_mask >> (d - 1)) & 1))
			continue;
		M = static_cast<s16>(ceil(pow(2.0, K / 12.0) - 1e-9));
		if (b_frozen) {
			ms0 = static_cast<f64>(M) * M / 3;
			ms3 = 4.0 * M * M / 3;
		} else {
			for (k = 0; k < M; k++) {
				s16 a = 2 * k + 1, bb = 2 * (M - k) - 1;
				ms0 += (a < bb ? a * a : bb * bb);
			}
			ms0 /= M;
			ms3 = (4.0 * M * M - 1) / 3;
		}
		msa = (9 * ms0 + 3 * ms3) / 12;
		lc = static_cast<s16>(ceil(M * (1 + sb))) + 2;
		if (lc < 2 * M)
			lc = 2 * M;
		lc += lc & 1;
		if (lc > V92_LC_MAX)
			continue;
		if (drn ? d == drn : msa * e2 * margin_used <= 1)
			break;
	}
	if (d < 1 && up) {
		cpd_fpe = cpd;
		cpd_fpe.ack = 0;
		DSP_DBG("v92: FPE CPd: as it is (%" PRId32 " bit/s: the next "
			"rate's points don't fit)\n",
			(cpd.drn + 17) * INT32_C(8000) / 6);
		return;
	}
	if (d < 1) {
		d = 1;
		M = 8;
		msa = 37;
		lc = 2 * M;
	}
	/* up a step at most, and only with the margin a renegotiation up
	   wants (2.5 times the one the rate was chosen with, at the rate we
	   have, 9.8 above): the data mode mse at this rate makes the next
	   ones look better than they are (the original library's own
	   exchange, without the prefilter, at 38666 and 40000 bit/s from
	   36000: its B1u came through or not by the data before it).  Not
	   up: the CPd as it is */
	if (!drn && d > cpd.drn) {
		f64 q = 256 * cpd.g * cpd.g / (dmse + 1e-9);
		s16 next = cpd.drn + 1;
		if (q >= margin_used * 2.5 && next <= 19 &&
		    (!up_mask || ((up_mask >> (next - 1)) & 1))) {
			fpe_design(next, true);
			return;
		}
		cpd_fpe = cpd;
		cpd_fpe.ack = 0;
		DSP_DBG("v92: FPE CPd: as it is (%" PRId32 " bit/s; margin "
			"%.1f against %.1f)\n",
			(cpd.drn + 17) * INT32_C(8000) / 6, q, margin_used);
		return;
	}
	cpd_fpe = cpd;
	cpd_fpe.drn = d;
	for (j = 0; j < 12; j++)
		cpd_fpe.M[j] = M;
	cpd_fpe.lc[0] = lc;
	for (j = 0; j < lc; j++)
		cpd_fpe.pts[0][j] = (2 * j + 1) * 16;
	cpd_fpe.g = 1 / (16 * sqrt(msa));
	cpd_fpe.ack = 0;
	DSP_DBG("v92: FPE CPd: %" PRId32 " bit/s, M %d, %d points (data mse "
		"%.5f)\n",
		(d + 17) * INT32_C(8000) / 6, M, 2 * lc, e2);
}

/* RM and RM' in data mode (Tables 25 and 26/V.92: the largest and the
   smallest class, in pairs), and the SUVu after them; 1 for a frame
   that carries no bits */
s16 V92Up::fpe_frame(const V92Cpd *c)
{
	static const char pat[11] = { 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0 };
	s16 j, rm = 0, rmp = 0, near = 0;

	/* 9 of the 11 classes: the largest and the smallest are next to
	   each other, a decision error turns one into the other (and data
	   has 9 of them in place 1 in M^9) */
	for (j = 0; j < 11; j++) {
		s16 t = pat[j] ? c->M[j] - 1 : 0,
			dd = (dk[j] - t + c->M[j] + 1) % c->M[j];
		rm += dk[j] == t;
		rmp += dk[j] == (pat[j] ? 0 : c->M[j] - 1);
		near += dd <= 2;
	}
	/* with the prefilter: RM's line signal is a large one of period
	   4, and the analogue modem's timing slip takes its points a whole
	   one off, the same way in every frame (data, at random, a little
	   each): all 11 within one of RM's classes (data has them 1 in
	   (M/3)^11, two frames running 1 in (M/3)^22) */
	rm = rm >= 9 || (pf_on && near == 11);
	rmp = rmp >= 9;
	switch (fpe_rx) {
	case 0:
		if (rx != V92R_DATA || dframes <= 48)
			return 0;
		fpe_rm = rm ? fpe_rm + 1 : 0;
		if (fpe_rm >= 2) {
			DSP_DBG("v92: RM at symbol %" PRId32 "\n", sym);
			/* SUVu follows 384T of RM and 24T of RM'
			   (9.9.2.2.2/V.92), and the analogue modem starts
			   its transmitter anew for it */
			fpe_suv = ddn - 24 + 408;
			if (pf_on)
				pf_rst = sym - (dsn - 1 - fpe_suv);
			fpe_rx = 1;
			fpe = 1;
			if (!rn) {
				rn = 1;
				rn_at = n;
			}
		}
		return rm;
	case 1:
		/* with the prefilter RM' is lost in the long precoder's
		   change: by the time */
		if (pf_on) {
			if (ddn - 12 < fpe_suv)
				return 1;
			goto suvu;
		}
		if (rmp) {
			DSP_DBG("v92: RM' at symbol %" PRId32 "\n", sym);
			fpe_rx = 2;
		}
		return 1;
	case 2:
		if (rmp)
			return 1;
	suvu:
		/* SUVu: the analogue modem's scrambler and differential
		   encoder start from zero */
		DSP_DBG("v92: FPE: SUVu from symbol %" PRId32 "\n", sym);
		fpe_rx = 3;
		fpe_eo = fpe_en = 0;
		fpe_early = 0;
		dscr = 0;
		dprev = 0;
		fr.init(SyncFrames::CP92);
		got_suvu = got_cpu = got_ack = got_e2u = 0;
		frame_zero = 0;
		return 0;
	}
	return 0;
}

/*
 *    the data mode receiver
 */

/* the modulus encoder's numbers: up to 12 * 8 bits */
struct Big {
	u32 w[4];               /* least significant first */

	/* this = v */
	void set(u32 v) { zero(w); w[0] = v; }
	/* this = this * m + a, modulo 2^128 */
	void muladd(u32 m, u32 a)
	{
		u64 c = a;
		for (s16 i = 0; i < 4; i++) {
			c += static_cast<u64>(w[i]) * m;
			w[i] = static_cast<u32>(c);
			c >>= 32;
		}
	}
	/* this = a - this */
	void rsub(const Big &a)
	{
		s64 br = 0;
		for (s16 i = 0; i < 4; i++) {
			s64 d =
				static_cast<s64>(a.w[i]) - w[i] - br;
			br = d < 0;
			w[i] = static_cast<u32>(d);
		}
	}
	/* -1, 0 or 1 as this is less than, equal to or more than a */
	s16 cmp(const Big &a) const
	{
		for (s16 i = 3; i >= 0; i--)
			if (w[i] != a.w[i])
				return w[i] < a.w[i] ? -1 : 1;
		return 0;
	}
	/* bit k, 0 the least significant */
	s16 bit(s16 k) const { return (w[k >> 5] >> (k & 31)) & 1; }
};

/* the nearest point of each 2D subset to (u, v), in grid units (the
   odd coordinates 2 eta + 1, up to lim) */
static void subset_pts(f32 u, f32 v, s16 lim, f32 dist[8],
		       s32 pt[8])
{
	s32 x0 = 2 * static_cast<s32>(floorf(u / 2)) + 1,
	    y0 = 2 * static_cast<s32>(floorf(v / 2)) + 1;
	s16 dx, dy, i;

	if (v34_subset_nearest_grid(u, v, lim, dist, pt))
		return;
	if (x0 > lim) x0 = lim;
	if (x0 < -lim) x0 = -lim;
	if (y0 > lim) y0 = lim;
	if (y0 < -lim) y0 = -lim;
	for (i = 0; i < 8; i++) {
		dist[i] = 1e30f;
		pt[i] = 0;
	}
	for (dx = -6; dx <= 6; dx += 2)
		for (dy = -6; dy <= 6; dy += 2) {
			s16 x = x0 + dx, y = y0 + dy, l;
			f32 dd;
			if (x < -lim || x > lim || y < -lim || y > lim)
				continue;
			l = v34_subset_label(x, y);
			dd = (u - x) * (u - x) + (v - y) * (v - y);
			if (dd < dist[l]) {
				dist[l] = dd;
				pt[l] = (static_cast<s32>(x) & 0xFFFF) |
					static_cast<s32>(y) << 16;
			}
		}
}

/* a trellis frame (tu[]) through the Viterbi decoder of the 16, 32 or 64
   state code (6.4.4/V.92: V.34's, with the 4D symbol of two pairs of
   symbols); the decided symbols after the decoding delay */
void V92Up::trellis_frame()
{
	f32 da[8], db[8];
	s32 ca[8], cb[8], out[2];
	s16 lim = 2 * cpd.lc[0] - 1;

	subset_pts(tu[0], tu[1], lim, da, ca);
	subset_pts(tu[2], tu[3], lim, db, cb);
	if (!vit.step(16 << cpd.trellis, 0, da, ca, db, cb, out))
		return;
	/* the odd coordinates back to indices */
	decided((static_cast<s16>(out[0] & 0xFFFF) - 1) / 2);
	decided(((out[0] >> 16) - 1) / 2);
	decided((static_cast<s16>(out[1] & 0xFFFF) - 1) / 2);
	decided(((out[1] >> 16) - 1) / 2);
}

/* a data mode symbol, y the equalizer's output: the nearest point in
   grid units (the equalizer's error, dmse, dmse_g), a fast parameter
   exchange's CPd taken up (at B1u, or early once the analogue modem is
   on its points), the checks of the slip and of the margin that ask
   for a fast parameter exchange or a renegotiation, the precoder's
   output rebuilt (prefilter), then the decision: at once, or by
   trellis frames of 4 symbols through the Viterbi decoder */
void V92Up::data_symbol(f32 y)
{
	/* a fast parameter exchange: B1u on the new CPd (with the
	   prefilter on it already, and the analogue modem's transmitter
	   starts anew) */
	if (fpe_rx == 4 && dsn == fpe_b1) {
		if (!fpe_early) {
			cpd_old = cpd;
			cpd = cpd_fpe;
			fpe_sw = 1;
		}
		/* its scrambler, modulus encoder, convolutional encoder
		   and precoder from zero (8.7.1/V.92): the paths through the
		   old code to their end, the new from state 0 (the
		   descrambler at B1u's first decision, decided()) */
		if (trellis_on) {
			s32 left[V92_VT][2];
			s16 m = vit.flush(left);
			for (s16 k = 0; k < m; k++) {
				decided((static_cast<s16>(left[k][0] & 0xFFFF) -
					 1) / 2);
				decided(((left[k][0] >> 16) - 1) / 2);
				decided((static_cast<s16>(left[k][1] & 0xFFFF) -
					 1) / 2);
				decided(((left[k][1] >> 16) - 1) / 2);
			}
			vit.init(0);
		}
		/* with precoding (and not the ESS modem's): its outputs
		   before go on through the line, no longer cancelled by its
		   precoder; those rebuilt (decided()) into the feedback, and
		   out of this symbol's output (the feedback was 0) */
		if (!pf_on && b_frozen && !pq_on && pq_xok) {
			for (s16 q = 0; q < V92_EQ_B; q++) {
				f32 x = fpe_b1 - 1 - q >= pq_xs0 ?
					static_cast<f32>(pq_xr[(fpe_b1 - 1 - q) &
						(V92_PMAX - 1)]) : 0;
				y -= b[q] * (x - dh[q]);
				dh[q] = x;
			}
		}
		pq_xs0 = fpe_b1;
		pq_xok = 1;
		DSP_DBG("v92: FPE: B1u at symbol %" PRId32 "\n", sym);
	}
	dsn++;
	s16 i = static_cast<s16>(sym % 12), lc = cpd.lc[0];
	/* in grid units: a point is (2 eta + 1) * 16 * G, or with the
	   prefilter the G.711 levels, at 2 eta + 1 and linear between */
	f32 u = pf_on ? pf_grid(&cpd, y) :
			  static_cast<f32>(y / (16 * cpd.g)),
	      t, err, eg, pq_c = 0;
	/* the ESS modem's negative points are a step (16 G) further out
	   than its positive ones' mirror, on the even grid units: the first
	   24 symbols' negative ones tell (and from then on, they go a unit
	   in) */
	/* the ESS modem's precoder takes its feedback to the grid unit
	   below (its output x = w - ceil(fb), fb = sum p1 x before): we
	   receive w - (ceil(fb) - fb), a fraction of a unit in from its
	   point.  Its rebuilt outputs (from our decisions) give fb, the
	   first 48 symbols' grid mse with and without tell */
	if (!pf_on && b_frozen) {
		f64 fb = 0;
		for (s16 k = 0; k < cpd.len[1] && k < V92_PMAX; k++)
			fb += cpd.coef[1][k] *
				pq_x[(dsn - 1 - k) & (V92_PMAX - 1)];
		fb /= 16384;
		/* its sum is not quite ours (its arithmetic): near a unit,
		   either side, the one nearer a point */
		f64 c = ceil(fb - 0.15), c2 = ceil(fb + 0.15);
		f32 ur = u + static_cast<f32>(c - fb),
		      ur2 = u + static_cast<f32>(c2 - fb);
		s32 eq = static_cast<s32>(floorf(ur / 2)),
		    eq2 = static_cast<s32>(floorf(ur2 / 2)),
		    ed = static_cast<s32>(floorf(u / 2));
		eq = eq < -lc ? -lc : eq > lc - 1 ? lc - 1 : eq;
		eq2 = eq2 < -lc ? -lc : eq2 > lc - 1 ? lc - 1 : eq2;
		ed = ed < -lc ? -lc : ed > lc - 1 ? lc - 1 : ed;
		if (c2 != c && fabsf(ur2 - 2 * eq2 - 1) < fabsf(ur - 2 * eq - 1)) {
			c = c2;
			ur = ur2;
			eq = eq2;
		}
		pq_x[dsn & (V92_PMAX - 1)] = 2 * eq + 1 - c;
		if (dsn <= 48) {
			pq_eq += (ur - 2 * eq - 1) * (ur - 2 * eq - 1);
			pq_ed += (u - 2 * ed - 1) * (u - 2 * ed - 1);
		}
		if (dsn == 48 && pq_eq * 3 < pq_ed * 2) {
			pq_on = 1;
			DSP_DBG("v92: the analogue modem's precoder on the grid "
				"unit below (grid mse %.3f, %.3f without)\n",
				pq_eq / 48, pq_ed / 48);
		}
		if (pq_on) {
			u = ur;
			pq_c = static_cast<f32>(c - fb);
		}
	}
	if (!pf_on && !pq_on) {
		if (dsn <= 24 && u < -0.5f) {
			f32 fo = (u - 1) / 2 - floorf((u - 1) / 2 + 0.5f);
			f32 fe = u / 2 - floorf(u / 2 + 0.5f);
			ns_odd += fo * fo;
			ns_even += fe * fe;
			ns_n++;
		}
		if (dsn == 24 && ns_n >= 6 && ns_even * 4 < ns_odd) {
			neg_step = 1;
			DSP_DBG("v92: the analogue modem's negative points a step "
				"out (grid mse %.3f on them, %.3f a step in)\n",
				ns_odd / ns_n, ns_even / ns_n);
		}
		if (neg_step && u < 0)
			u += 1;
	}
	s32 eta = static_cast<s32>(floorf(u / 2));

	/* the nearest point (for the equalizer, and without trellis
	   decoding the decision) */
	if (eta < -lc)
		eta = -lc;
	if (eta > lc - 1)
		eta = lc - 1;
	t = pf_on ? pf_point(&cpd, eta) :
		    static_cast<f32>(
			    (2 * eta + 1 - (neg_step && eta < 0) - pq_c) * 16 *
			    cpd.g);
	err = t - y;
	eg = u - (2 * eta + 1);
	dmse += 0.005 * (err * err - dmse);
	dmse_g += 0.005 * (eg * eg - dmse_g);
	/* with the prefilter: has the analogue modem taken up our new
	   CPd? (the grid mse on it, against the old one's) */
	if (pf_on && fpe_rx == 3 && cpd_sent && !fpe_early) {
		f32 un = pf_grid(&cpd_fpe, y);
		s32 en = static_cast<s32>(floorf(un / 2));
		if (en < -cpd_fpe.lc[0])
			en = -cpd_fpe.lc[0];
		if (en > cpd_fpe.lc[0] - 1)
			en = cpd_fpe.lc[0] - 1;
		un -= 2 * en + 1;
		fpe_eo += 0.05 * (eg * eg - fpe_eo);
		fpe_en += 0.05 * (un * un - fpe_en);
		if (fpe_en < 0.05 && fpe_eo > 4 * fpe_en) {
			DSP_DBG("v92: FPE: the analogue modem on the new CPd "
				"at symbol %" PRId32 " (grid mse %.3f, %.3f on "
				"the old)\n", sym, fpe_en, fpe_eo);
			/* its points, that is: the frames keep the old
			   moduli until B1u (its transmitter takes up the
			   rest of the CPd there) */
			fpe_early = 1;
			cpd_old = cpd;
			cpd = cpd_fpe;
			fpe_sw = 1;
			fpe_b1 = INT32_MAX;
		}
	}
	/* decisions near the middle between two points */
	if (fabsf(eg) > 0.6f)
		dfar++;
	/* with the prefilter: the analogue modem's timing slips (the
	   residual's fit has it), and the grid mse (over a second) is up
	   by 0.02 on what it was 3 s into the design: a design for the slip
	   in a fast parameter exchange at the same rate, well before the
	   decisions suffer (DSP_V92_SLIP=0: none, the renegotiation below
	   once they do) */
	if (pf_on) {
		sl_gm += (eg * eg - sl_gm) / 8000;
		if (slip_ok && !fpe_none && connected && !rn && !fpe_req &&
		    !pf_new && sl_base > 0 && sl_gm > sl_base + 0.02 &&
		    sl_n % 400 == 0) {
			f64 g, t, x;
			if (!pf_slip_fit(&g, &t, &x) &&
			    fabs(t) >= V92_SLIP_MIN && x >= 0.1) {
				DSP_DBG("v92: slip %+.5f (gain %+.4f, %.0f %% "
					"of the residual), grid mse %.4f against "
					"%.4f: fast parameter exchange\n", t, g,
					100 * x, sl_gm, sl_base);
				fpe_slip = fpe_req = 1;
			}
		}
	}
	/* the margin against the one our rate was chosen with: half of it
	   for 0.5 s, renegotiate down; 2.5 times for 10 s (and a minute
	   since the last), up (9.8/V.92) */
	if (connected && !rn && dframes > 48) {
		f64 q = pf_on ? 1 / (dmse_g + 1e-9) :
			256 * cpd.g * cpd.g / (dmse + 1e-9);
		/* with the prefilter the grid mse creeps up (the analogue
		   modem's transmitter slips against the network's clock,
		   and the network's codec no longer gets its levels), a
		   while without errors: down (a new design for the timing
		   as it is now) only when that reaches decisions (rms 0.3
		   of the half distance) */
		f64 lo = margin_used / 2;
		if (pf_on && lo > 1 / 0.09)
			lo = 1 / 0.09;
		rn_low = q < lo ? rn_low + 1 : 0;
		rn_high = q > margin_used * 2.5 ? rn_high + 1 : 0;
		if (rn_low >= 4000 ||
		    (rn_high >= 80000 && n - rn_last >= 8000L * 60 &&
		     cpd.drn < V92_DRN_MAX)) {
			DSP_DBG("v92: margin %.1f against %.1f: %s\n", q,
				margin_used, rn_low ? "renegotiate down" :
				"fast parameter exchange up");
			/* down: the line changed, train anew; up: the
			   same line with less noise, the rate alone (with
			   the prefilter if its design has the next rate) */
			if (rn_low || fpe_none)
				rn_req = 1;
			else if (!pf_on || pf_rate(cpd.drn + 1))
				fpe_req = 1;
			/* and down, below this rate from now on: the
			   training's mse, that chose it, misses G.711's
			   noise on the far points (without the prefilter) */
			drn_cap = rn_low ? cpd.drn - 1 : 0;
			rn_low = rn_high = 0;
		}
	}
	/* faster than in training: the analogue modem's signal wanders a
	   little (with A-law, slower steps let the mse double in 10 s) */
	adapt(sym, err, 0.002f);
	if (pf_on) {
		/* the precoder's output, from the decision (for a new
		   start of the analogue modem's transmitter) */
		f64 xh = t, lim = 4.0 * cpd.pts[0][cpd.lc[0] - 1];
		for (s16 k = 0; k < V92_PF_B && sym - 1 - k >= pf_s0; k++)
			xh -= pf_rb[k] * pf_xr[(sym - 1 - k) & (V92_PF_XR - 1)];
		pf_xr[sym & (V92_PF_XR - 1)] =
			xh > lim ? lim : xh < -lim ? -lim : xh;
		pf_slip_sample();
	}
	/* with precoding, the transmitter has taken the data symbols' own
	   interference away: only that of those before B1u is left */
	push(dh, b_frozen ? 0 : t);
	if (!trellis_on) {
		decided(eta);
		return;
	}
	tu[i % 4] = u;
	if (i % 4 == 3)
		trellis_frame();
}

/* a decided symbol, eta, of data frame interval vi */
void V92Up::decided(s16 eta)
{
	s32 idx = ddn++;
	if (fpe_sw && idx >= fpe_b1)
		fpe_sw = 0;
	/* a fast parameter exchange's B1u: the analogue modem's scrambler
	   and differential encoder from zero (8.7.1/V.92) */
	if (fpe_rx >= 4 && idx == fpe_b1) {
		dscr = 0;
		dprev = 0;
	}
	/* until B1u of a fast parameter exchange: the CPd before it */
	const V92Cpd *c = fpe_sw ? &cpd_old : &cpd;
	s16 i = vi, M = c->M[i], K;

	/* with precoding: the analogue modem's precoder output for it, the
	   point plus its feedback (6.4.2/V.92), from the decoded points
	   (the line hardly passes 4 kHz: a slicer's few wrong points would
	   leave that tone in it), for a fast parameter exchange's B1u.
	   Where the precoder's recursion grows (its modem keeps its output
	   small by the points it takes), a rounding not quite its own soon
	   runs away: past twice the outermost point, none */
	if (!pf_on && b_frozen && !pq_on && pq_xok) {
		f64 x = (2 * eta + 1 - (neg_step && eta < 0)) * 16.0 * c->g;
		for (s16 k = 0; k < c->len[1] && k < V92_PMAX &&
			     idx - 1 - k >= pq_xs0; k++)
			x += c->coef[1][k] / 16384.0 *
				pq_xr[(idx - 1 - k) & (V92_PMAX - 1)];
		pq_xr[idx & (V92_PMAX - 1)] = x;
		if (!(fabs(x) <= 2 * (2 * c->lc[0] + 1) * 16.0 * c->g)) {
			pq_xok = 0;
			DSP_DBG("v92: the precoder's output rebuilt runs away "
				"at symbol %" PRId32 "\n", idx);
		}
	}

	vi = (vi + 1) % 12;
	/* the class: eta = K + zM, and on the 4th symbol of a trellis
	   frame 2K + 2zM + parity */
	if (i % 4 == 3)
		K = ((eta - (eta & 1)) / 2) % M;
	else
		K = eta % M;
	if (K < 0)
		K += M;
	dk[i] = K;
	if (i == 11) {
		Big R, Mt, R2;
		s16 j, nb = 2 * (c->drn + 17), sgn;
		unsigned char bits[80];
		/* RM and RM' carry no bits */
		if (fpe_frame(c))
			return;
		R.set(0);
		Mt.set(1);
		for (j = 11; j >= 0; j--)
			R.muladd(c->M[j], dk[j]);
		for (j = 0; j < 12; j++)
			Mt.muladd(c->M[j], 0);
		/* Mt - 1 */
		R2.set(1);
		R2.rsub(Mt);
		if (dprev)
			R.rsub(R2);
		/* R > (Mt - 1) / 2, as 2R > Mt - 1 */
		{
			Big tt = R;
			tt.muladd(2, 0);
			sgn = tt.cmp(R2) > 0;
		}
		dprev ^= sgn;
		for (j = 0; j < nb; j++)
			bits[j] = static_cast<unsigned char>(
				descramble(&dscr, SCR_GPA, R.bit(j)));
		if (fpe_rx == 3) {
			/* SUVu, CPu, SUVu', then E2u: a frame of zeros */
			s16 z = 0;
			for (j = 0; j < nb; j++) {
				frame_bits(bits[j]);
				z += !bits[j];
			}
			if (z == nb && got_ack && !lose_e2u) {
				fpe_rx = 4;
				fpe_fb = 0;
				derrs = 0;
				/* 48 frames of FB1u, then B1u (and with the
				   prefilter, the analogue modem's transmitter
				   anew) */
				fpe_b1 = idx + 1 + 48 * 12;
				if (pf_on) {
					pf_rst = sym - (dsn - 1 - fpe_b1);
					pf_new_at = pf_rst;
				}
				DSP_DBG("v92: FPE: E2u\n");
			}
			return;
		}
		if (fpe_rx == 4) {
			/* FB1u: ones, at the old parameters */
			s16 z = 0;
			for (j = 0; j < nb; j++)
				z += !bits[j];
			derrs += z;
			b1z[fpe_fb] = static_cast<unsigned char>(z);
			if (++fpe_fb == 48) {
				char zs[200];
				s16 q, o = 0;
				for (q = 0; q < 48; q++)
					o += snprintf(zs + o, sizeof(zs) - o,
						      " %d", b1z[q]);
				DSP_DBG("v92: FPE: FB1u, %" PRId32 " zeros in "
					"%d bits; by frame:%s\n", derrs, 48 * nb,
					zs);
				fpe_rx = 5;
				dframes = derrs = 0;
				rn_rxd = 1;
			}
			return;
		}
		dframes++;
		if (dframes <= 48) {
			/* B1u: ones */
			s16 z = 0;
			for (j = 0; j < nb; j++)
				z += !bits[j];
			derrs += z;
			b1z[dframes - 1] = static_cast<unsigned char>(z);
			if (dframes == 48) {
				char zs[200];
				s16 q, o = 0;
				for (q = 0; q < 48; q++)
					o += snprintf(zs + o, sizeof(zs) - o,
						      " %d", b1z[q]);
				DSP_DBG("v92: B1u zeros by frame:%s\n", zs);
				DSP_DBG("v92: B1u: %" PRId32 " zeros in %d "
					"bits, mse %.4f\n", derrs, 48 * nb,
					dmse);
				/* from frame 4 on: after a renegotiation the
				   original library's precoder starts from
				   the data before it */
				for (j = 0, z = 0; j < 4; j++)
					z += b1z[j];
				b1_bad = (derrs - z) * 20 > 44 * nb;
				if (fpe_rx == 5)
					fpe_rx = 0;
			}
		} else
			link.put(bits, nb);
		if ((dframes & 1023) == 0) {
			/* the feed forward taps' centre of gravity: the
			   analogue modem's symbol timing against ours */
			f64 c = 0, w = 0;
			for (j = 0; j < V92_EQ_F; j++) {
				c += j * f[j] * f[j];
				w += f[j] * f[j];
			}
			DSP_DBG("v92: data frame %" PRId32 ", mse %.4f, "
				"%" PRId32 " uncertain, taps at %.3f\n",
				dframes, dmse, dfar, c / w);
			dfar = 0;
		}
	}
}

/*
 *    transmitter
 */

/* our CPd: the fastest rate whose uniform constellation the mse of
   TRN1u allows, of those the analogue modem has: the half distance
   between points at least sqrt(V92_MARGIN) times the rms error (the
   errors have longer tails than a normal distribution's: 1 % of the
   decisions are 0.6 of the half distance off, at 5.7 times the rms) */
#define V92_MARGIN      40
/* with precoding (no decision feedback in the receiver) and the trellis
   code decoded: on netsim's u-law line 36000 bit/s go without errors at
   an mse that asks for 9.3 (16 state code), 38667 make a few at 5.8 (half
   as many with the 64 state code) */
#define V92_MARGIN_CODED 8
/* the precoder from our feedback taps shrunk by gamma^j (the points the
   analogue modem needs reach M (1 + sum |b|), see design()); the feed
   forward taps fitted to the last decisions with that feedback, by least
   squares.  Returns -1 if there is no fit. */
#define V92_FIT         1536
/* (see V92_FIT): 0, or -1 if there is no fit */
s16 V92Up::precoder_fit(f64 gamma, f64 *bg, f64 *fg, f64 *e2)
{
	std::vector<f64> Av(V92_EQ_F * V92_EQ_F);   /* (as in train) */
	f64 *A = Av.data();
	f64 v[V92_EQ_F], phi[V92_EQ_F], g = 1;
	s16 i, j;
	s32 s0 = sym - V92_FIT, sn;

	for (j = 0; j < V92_EQ_B; j++) {
		g *= gamma;
		bg[j] = b[j] * g;
	}
	std::fill_n(A, Av.size(), 0);
	zero(v);
	for (sn = s0; sn < sym; sn++) {
		s32 base = eqL + sn - V92_EQ_PRE;
		f64 t = dring[sn & (V92_DR - 1)];
		for (j = 0; j < V92_EQ_B; j++)
			t += bg[j] * dring[(sn - 1 - j) & (V92_DR - 1)];
		for (i = 0; i < V92_EQ_F; i++)
			phi[i] = at(buf, base + i);
		for (i = 0; i < V92_EQ_F; i++) {
			for (j = 0; j < V92_EQ_F; j++)
				A[i * V92_EQ_F + j] += phi[i] * phi[j];
			v[i] += phi[i] * t;
		}
	}
	for (i = 0; i < V92_EQ_F; i++)
		A[i * V92_EQ_F + i] *= 1 + 1e-6;
	if (solve(A, v, fg, V92_EQ_F))
		return -1;
	*e2 = 0;
	for (sn = s0; sn < sym; sn++) {
		s32 base = eqL + sn - V92_EQ_PRE;
		f64 t = dring[sn & (V92_DR - 1)], y = 0;
		for (j = 0; j < V92_EQ_B; j++)
			t += bg[j] * dring[(sn - 1 - j) & (V92_DR - 1)];
		for (i = 0; i < V92_EQ_F; i++)
			y += fg[i] * at(buf, base + i);
		*e2 += (y - t) * (y - t);
	}
	*e2 /= V92_FIT;
	return 0;
}

/* z1 and p2 only where the analogue modem's INFO1a has them (bits
   12:13, Table 18/V.92: 0 is p1 and z2 alone, 1 adds z1, 2 adds p2): the
   ESS modem's 0 takes no CPd with them */
void V92Up::fit_sections(V92Cpd *c) const
{
	if (!(ia.sections & 1)) {
		c->len[0] = 0;
		zero(c->coef[0]);
	}
	if (!(ia.sections & 2)) {
		c->len[3] = 0;
		zero(c->coef[3]);
	}
}

/**
 * The rate that a test asks for: DSP_V92_UP_DRN, or rn_drn (used up
 * here).
 *
 * @return  the rate (drn), or -1 when no rate is asked for
 */
s16 V92Up::design_fix()
{
	if (rn_drn) {
		const s16 d = rn_drn;
		rn_drn = 0;
		return d;
	}
	const char *e = env("DSP_V92_UP_DRN");
	return e ? static_cast<s16>(atoi(e)) : -1;
}

/**
 * Whether design() must make our CPd before it goes: there is none
 * yet, a renegotiation wants a new one, or the design in parts is not
 * over (its last part writes cpd.drn before design() takes it).
 *
 * @return  true when a design is due
 */
bool V92Up::design_due() const
{
	return !cpd.drn || cpd_new || pfj != V92_PFJ_IDLE;
}

/**
 * Whether our CPd can go: true when no design is due, or when it is
 * ready.  A design with the prefilter goes in parts (issue 388): the
 * first call makes the fit of the channel, and each next call makes
 * one more part when V92_PF_PACE samples went by.  Until then, the
 * caller sends SUVd.
 *
 * @return  true when design() can make CPd now
 */
bool V92Up::design_ready()
{
	if (fpe || !pf_parts || !design_due())
		return true;
	if (pfj == V92_PFJ_IDLE) {
		if (rx != V92R_TRN2 || sym - e2u_sym <= V92_PF_FIT + 32)
			return true;
		pfj_fix = design_fix();
		pfj = V92_PFJ_FIT;
	} else if (pfj >= V92_PFJ_YES) {
		return true;
	} else if (rx != V92R_TRN2) {
		/* (TRN2u is over, a renegotiation for one: no prefilter,
		   as the design in one piece would not have one now) */
		pfj = V92_PFJ_NO;
		return true;
	} else if (n - pfj_at < V92_PF_PACE) {
		return false;
	}
	pfj_at = n;
	pf_part();
	return pfj >= V92_PFJ_YES;
}

/* our CPd, in cpd, from TRN2u: with the prefilter when pf_design() has
   one; otherwise the fastest rate of up_mask whose points the mse (of
   the precoder's fit, or TRN1u's without precoding) allows with the
   margin, the precoder our feedback taps shrunk by one of gammas (the
   receiver keeps that fit's feed forward taps, b_frozen), and the
   trellis code.  DSP_V92_UP_DRN or rn_drn (a test) fix the rate */
void V92Up::design()
{
	static const f64 gammas[] = { 1, 0.97, 0.94, 0.9, 0.85, 0.8,
					 0.7, 0.6, 0.5 };
#define NG      (s16)std::size(gammas)
	f64 bgs[NG][V92_EQ_B], fgs[NG][V92_EQ_F], e2s[NG], sbs[NG];
	s16 ng = 0, drn, M = 8, i, j, lc = 0, best = -1;
	f64 msa = 0;
	s16 fix;
	s16 pre = env_on("DSP_V92_PRECODE");
	f64 margin;

	trellis_on = !plain && env_on("DSP_V92_TRELLIS");
	if (pfj == V92_PFJ_IDLE) {
		/* the prefilter, if it works out (DSP_V92_PREFILTER=0:
		   not) */
		fix = design_fix();
		if (rx == V92R_TRN2 && sym - e2u_sym > V92_PF_FIT + 32 &&
		    pf_design(fix))
			return;
	} else {
		/* the design in parts is over (design_ready()) */
		const bool yes = pfj == V92_PFJ_YES;
		fix = pfj_fix;
		pfj = V92_PFJ_IDLE;
		if (yes)
			return;
	}

	/* the precoders to choose from: our feedback taps, shrunk or not
	   (the more, the fewer points the analogue modem needs, but the
	   more of the channel's interference is left to the feed forward
	   taps), each with its fit; without precoding, the training's */
	if (pre && rx == V92R_TRN2 && sym - e2u_sym > V92_FIT + 32)
		for (i = 0; i < NG; i++) {
			if (precoder_fit(gammas[i], bgs[ng], fgs[ng],
					 &e2s[ng]))
				continue;
			sbs[ng] = 0;
			for (j = 0; j < V92_EQ_B; j++)
				sbs[ng] += fabs(bgs[ng][j]);
			DSP_DBG("v92: precoder %.2f: mse %.5f, sum |b| %.2f\n",
				gammas[i], e2s[ng], sbs[ng]);
			ng++;
		}
	if (!ng)
		pre = 0;
	margin = env("DSP_V92_MARGIN") ? env_double("DSP_V92_MARGIN") :
		pre && trellis_on ? V92_MARGIN_CODED : V92_MARGIN;
	margin_used = margin;
	for (drn = fix >= 0 ? 19 : V92_DRN_MAX; drn >= 1 && best < 0; drn--) {
		s16 K = 2 * (drn + 17), k, g;
		f64 ms3 = 0, ms0 = 0;
		if (up_mask && !((up_mask >> (drn - 1)) & 1))
			continue;
		if (drn_cap > 0 && drn > drn_cap && fix < 0)
			continue;
		M = static_cast<s16>(ceil(pow(2.0, K / 12.0) - 1e-9));
		if (pre) {
			/* the precoder's output: uniform over M points (2M
			   on the trellis frame's 4th symbol) */
			ms0 = static_cast<f64>(M) * M / 3;
			ms3 = 4.0 * M * M / 3;
		} else {
			/* least power of a class (points 2j + 1), and all
			   2M points on the trellis frame's 4th symbol */
			for (k = 0; k < M; k++) {
				s16 a = 2 * k + 1, bb = 2 * (M - k) - 1;
				ms0 += (a < bb ? a * a : bb * bb);
			}
			ms0 /= M;
			ms3 = (4.0 * M * M - 1) / 3;
		}
		msa = (9 * ms0 + 3 * ms3) / 12;
		for (g = 0; g < (pre ? ng : 1); g++) {
			f64 e2 = pre ? e2s[g] : mse_trn;
			/* the points: with precoding the 4th symbol's reach
			   M (1 + sum |b|); 2M at least, and an even number
			   of positive ones (the original library takes one
			   point too many on the 4th symbol otherwise) */
			s32 l = static_cast<s32>(
					ceil(M * (1 + (pre ? sbs[g] : 0)))) +
				2;
			if (l < 2 * M)
				l = 2 * M;
			l += l & 1;
			if (l > V92_LC_MAX)
				continue;
			if (fix >= 0 ? drn != fix : msa * e2 * margin > 1)
				continue;
			if (best < 0 || (pre && e2 < e2s[best])) {
				best = g;
				lc = l;
			}
		}
	}
	drn++;
	if (best < 0) {
		/* the slowest, without precoding */
		drn = 1;
		M = 8;
		msa = 37;
		lc = 2 * M;
		pre = 0;
		best = 0;
	}
	zero(cpd);
	cpd.drn = drn;
	for (i = 0; i < 12; i++)
		cpd.M[i] = M;
	/* precoder: our decision feedback (the receiver keeps its feed
	   forward part); 4 taps at least in each section, as the original
	   library's filters have a multiple of 4 taps (and fail on none) */
	cpd.len[0] = 4;
	cpd.len[1] = pre ? V92_EQ_B : 4;
	cpd.len[2] = 4;
	cpd.len[3] = 4;
	fit_sections(&cpd);
	cpd.coef[2][0] = 32767;
	if (pre) {
		copy_array(f, fgs[best]);
		mse_trn = static_cast<f32>(e2s[best]);
		for (j = 0; j < V92_EQ_B; j++) {
			long q = lrint(-bgs[best][j] * 16384);
			q = q > 32767 ? 32767 : q < -32768 ? -32768 : q;
			cpd.coef[1][j] = static_cast<s16>(q);
			b[j] = -q / 16384.0;
		}
		b_frozen = 1;
	}
	cpd.ncon = 1;
	cpd.lc[0] = lc;
	for (j = 0; j < lc; j++)
		cpd.pts[0][j] = (2 * j + 1) * 16;
	cpd.g = 1 / (16 * sqrt(msa));
	/* the 64 state code (DSP_V92_TRELLIS=16 or 32 for another, 0 for
	   none decoded): at 38667 bit/s it makes half the errors of the
	   16 state one */
	cpd.trellis = 2;
	if (env("DSP_V92_TRELLIS"))
		cpd.trellis = env_int("DSP_V92_TRELLIS") == 16 ? 0 :
			env_int("DSP_V92_TRELLIS") == 32 ? 1 : 2;
	DSP_DBG("v92: CPd: %" PRId32 " bit/s, M %d, %d points, G %.5f (mse "
		"%.5f)%s, %d state trellis%s\n",
		(drn + 17) * INT32_C(8000) / 6, M, 2 * lc, cpd.g, mse_trn,
		pre ? ", precoding" : "", 16 << cpd.trellis,
		trellis_on ? "" : " (not decoded)");
	if (pre)
		DSP_DBG("v92: precoder p1 %d %d %d %d %d %d %d %d %d %d %d %d "
			"%d %d %d %d (%.2f)\n", cpd.coef[1][0],
			cpd.coef[1][1], cpd.coef[1][2], cpd.coef[1][3],
			cpd.coef[1][4], cpd.coef[1][5], cpd.coef[1][6],
			cpd.coef[1][7], cpd.coef[1][8], cpd.coef[1][9],
			cpd.coef[1][10], cpd.coef[1][11], cpd.coef[1][12],
			cpd.coef[1][13], cpd.coef[1][14], cpd.coef[1][15],
			gammas[best]);
#undef NG
}

/*
 *    the prefilter design (6.4.2/V.92)
 *
 *    The channel from the analogue modem's transmitter to the network's
 *    samples, ch, by least squares on TRN2u (the prefilter and the
 *    precoder do not run yet then).  The prefilter, G z2 = w, makes
 *    ch * w a response with its main tap 1 at a delay d, the precoder's
 *    taps after it, and as little as can be elsewhere (with some |w|^2
 *    for the noise); the precoder takes those taps away, and what the
 *    network samples is the point itself.  So the points are G.711
 *    levels, the quantizer does not add to them, and the receiver reads
 *    the level at d.  The power, E (w * x)^2 <= 1 (as G says), sets how
 *    far out the points go, and so their least gap; the rate is the
 *    highest at which a simulation through ch and G.711, with the noise
 *    the fit found beyond G.711's own, makes (almost) no errors.
 */

/* the channel: received sample at eqL + n = sum ch[j + PRE] x(n - j),
   j = -V92_CH_PRE .. V92_CH_POST, from TRN2u's decisions; the fit's
   error (*e2) and the part of it G.711's quantization explains (*q2) */
s16 V92Up::ch_fit(f64 *e2, f64 *q2)
{
	std::vector<f64> Av(V92_CH * V92_CH);       /* (as in train) */
	f64 *A = Av.data();
	f64 v[V92_CH], phi[V92_CH];
	s32 s0 = sym - V92_PF_FIT + V92_CH_POST, s1 = sym - 1 - V92_CH_PRE,
		sn;
	s32 cnt = 0;
	s16 i, j;

	std::fill_n(A, Av.size(), 0);
	zero(v);
	/* the first row of A, and v: all of the samples */
	for (sn = s0; sn <= s1; sn++) {
		f64 r = at(buf, eqL + sn);
		for (j = 0; j < V92_CH; j++)
			phi[j] = dring[(sn + V92_CH_PRE - j) & (V92_DR - 1)];
		for (j = 0; j < V92_CH; j++)
			A[j] += phi[0] * phi[j];
		for (i = 0; i < V92_CH; i++)
			v[i] += phi[i] * r;
	}
	/* the other rows: A[i + 1][j + 1] is A[i][j] one sample earlier,
	   thus A[i][j] with the term before s0 and without the term at
	   s1.  The upper triangle, then its mirror */
	auto x = [this](s32 t) {
		return static_cast<f64>(
			dring[(t + V92_CH_PRE) & (V92_DR - 1)]);
	};
	for (i = 0; i + 1 < V92_CH; i++) {
		const f64 a0 = x(s0 - 1 - i), a1 = x(s1 - i);
		for (j = i; j + 1 < V92_CH; j++)
			A[(i + 1) * V92_CH + j + 1] = A[i * V92_CH + j] +
				a0 * x(s0 - 1 - j) - a1 * x(s1 - j);
	}
	for (i = 1; i < V92_CH; i++)
		for (j = 0; j < i; j++)
			A[i * V92_CH + j] = A[j * V92_CH + i];
	for (i = 0; i < V92_CH; i++)
		A[i * V92_CH + i] *= 1 + 1e-6;
	if (solve(A, v, ch, V92_CH))
		return -1;
	*e2 = *q2 = 0;
	for (sn = s0; sn <= s1; sn++, cnt++) {
		f64 r = at(buf, eqL + sn), y = 0, a = fabs(r);
		s16 lo = 0, hi = 127, k;
		for (j = 0; j < V92_CH; j++)
			y += ch[j] * dring[(sn + V92_CH_PRE - j) & (V92_DR - 1)];
		*e2 += (r - y) * (r - y);
		/* the level's step */
		while (lo < hi) {
			s16 m = (lo + hi) / 2;
			if (pf_lev[m] < a)
				lo = m + 1;
			else
				hi = m;
		}
		k = lo;
		f64 st = k < 127 ? pf_lev[k + 1] - pf_lev[k] :
			pf_lev[k] - pf_lev[k - 1];
		if (k > 0 && pf_lev[k] - pf_lev[k - 1] < st)
			st = pf_lev[k] - pf_lev[k - 1];
		*q2 += st * st / 12;
	}
	*e2 /= cnt;
	*q2 /= cnt;
	return 0;
}

/**
 * Add or subtract the outer product of row k of H (H(k, i) = ch[k - i],
 * 0 outside the channel) to or from A (V92_PF_W x V92_PF_W).
 *
 * @param A    the matrix
 * @param ch   the channel
 * @param k    the row of H
 * @param add  true: add, false: subtract
 */
static void pf_outer(f64 *A, const f64 *ch, s16 k, bool add)
{
	const s16 i0 = k - V92_CH + 1 > 0 ? k - V92_CH + 1 : 0,
		  i1 = k < V92_PF_W - 1 ? k : V92_PF_W - 1;
	for (s16 i = i0; i <= i1; i++) {
		const f64 hi = ch[k - i];
		f64 *a = A + i * V92_PF_W;
		if (add)
			for (s16 j = i0; j <= i1; j++)
				a[j] += hi * ch[k - j];
		else
			for (s16 j = i0; j <= i1; j++)
				a[j] -= hi * ch[k - j];
	}
}

/**
 * The prefilter for ch: w, the delay d and the precoder's taps.  For
 * each delay, the least squares fit makes ch * w a response with its
 * main tap at the delay, the precoder's taps after it (free), and as
 * little as can be elsewhere.
 *
 * @param n0     the weight of |w|^2 (the noise), against the channel's
 *               power
 * @param resid  the interference left (against the main tap's power)
 * @param dfix   the delay to use; -1: the best of 0 to 40
 * @return       0, or -1 when no delay has a prefilter
 */
s16 V92Up::pf_filter(f64 n0, f64 *resid, s16 dfix)
{
	enum { K = V92_CH + V92_PF_W - 1 };
	/* (as in train) */
	std::vector<f64> Av(V92_PF_W * V92_PF_W), Lv(V92_PF_W * V92_PF_W);
	f64 *A = Av.data(), *L = Lv.data();
	f64 w[V92_PF_W], rhs[V92_PF_W], c[K], best = -1, hh = 0;
	s16 i, j, k, d;
	const s16 d0 = dfix < 0 ? 0 : dfix, d1 = dfix < 0 ? 40 : dfix;

	for (j = 0; j < V92_CH; j++)
		hh += ch[j] * ch[j];
	/* A = H'H (Toeplitz) less the rows of the main tap and of the
	   precoder's taps, which are free */
	for (i = 0; i < V92_PF_W; i++)
		for (j = 0; j < V92_PF_W; j++) {
			f64 t = 0;
			s16 l = abs(i - j);
			for (k = 0; k + l < V92_CH; k++)
				t += ch[k] * ch[k + l];
			A[i * V92_PF_W + j] = t;
		}
	for (k = d0 + V92_CH_PRE; k <= d0 + V92_CH_PRE + V92_PF_B; k++)
		pf_outer(A, ch, k, false);
	for (d = d0; d <= d1; d++) {
		s16 kd = d + V92_CH_PRE;
		f64 J = 0, ww = 0, r = 0;
		if (kd + V92_PF_B >= K)
			break;
		/* the next delay: the free rows move on by one */
		if (d > d0) {
			pf_outer(A, ch, kd - 1, true);
			pf_outer(A, ch, kd + V92_PF_B, false);
		}
		for (i = 0; i < V92_PF_W; i++)
			rhs[i] = kd - i >= 0 && kd - i < V92_CH ? ch[kd - i] : 0;
		/* (A is symmetric and, with the noise's weight on its
		   diagonal, positive definite) */
		lsq_solve(A, rhs, V92_PF_W, 0, n0 * hh, L, w);
		for (i = 0; i < V92_PF_W; i++)
			r += (kd - i >= 0 && kd - i < V92_CH ? ch[kd - i] : 0) *
				w[i];
		if (fabs(r) < 1e-12)
			continue;
		for (i = 0; i < V92_PF_W; i++) {
			w[i] /= r;
			ww += w[i] * w[i];
		}
		for (k = 0; k < K; k++) {
			c[k] = 0;
			for (i = 0; i < V92_PF_W; i++)
				if (k - i >= 0 && k - i < V92_CH)
					c[k] += ch[k - i] * w[i];
			if (k < kd || k > kd + V92_PF_B)
				J += c[k] * c[k];
		}
		*resid = J;
		J += n0 * hh * ww;
		if (best < 0 || J < best) {
			best = J;
			pf_d = d;
			copy_array(pf_w, w);
			for (k = 0; k < V92_PF_B; k++)
				pf_b[k] = c[kd + 1 + k];
		}
	}
	if (best < 0)
		return -1;
	/* what is left with the chosen one */
	{
		s16 kd = pf_d + V92_CH_PRE;
		f64 J = 0;
		for (k = 0; k < K; k++) {
			f64 t = 0;
			for (i = 0; i < V92_PF_W; i++)
				if (k - i >= 0 && k - i < V92_CH)
					t += ch[k - i] * pf_w[i];
			if (k < kd || k > kd + V92_PF_B)
				J += t * t;
		}
		*resid = J;
	}
	return 0;
}

/* lc positive points: G.711 levels, each gap at least gap (the first
   from 0 at least half of it); 0 if the levels run out */
s16 V92Up::pf_points(s16 gap, s16 lc, s16 *pts)
{
	s16 k, n = 0;
	for (k = 0; k < 128 && n < lc; k++) {
		s32 v = pf_lev[k];
		if ((n == 0 && 2 * v >= gap && v > 0) ||
		    (n > 0 && v - pts[n - 1] >= gap))
			pts[n++] = static_cast<s16>(v);
	}
	return n == lc;
}

/* a value (in the points' units) in grid units: the point eta at
   2 eta + 1, linear in between */
f32 V92Up::pf_grid(const V92Cpd *c, f32 r) const
{
	const s32 *p = c->pts[0];
	s16 lc = c->lc[0], lo = 0, hi = lc - 1;
	f32 a = fabsf(r), u;

	if (a < p[0])
		u = a / p[0];
	else if (a >= p[lc - 1])
		u = 2 * lc - 1 +
		    2 * (a - p[lc - 1]) /
			    static_cast<f32>(lc > 1 ? p[lc - 1] - p[lc - 2] :
							p[0]);
	else {
		while (hi - lo > 1) {
			s16 m = (lo + hi) / 2;
			if (p[m] <= a)
				lo = m;
			else
				hi = m;
		}
		u = 2 * lo + 1 +
		    2 * (a - p[lo]) / static_cast<f32>(p[hi] - p[lo]);
	}
	return r < 0 ? -u : u;
}

/* point eta (-lc to lc - 1) in the points' units: pts[eta], or less
   pts[-eta - 1] for a negative one */
f32 V92Up::pf_point(const V92Cpd *c, s16 eta) const
{
	return eta >= 0 ? static_cast<f32>(c->pts[0][eta]) :
			  -static_cast<f32>(c->pts[0][-eta - 1]);
}

/**
 * FIR filter, four outputs at a time: y[n] = sum of h[k] x[n - k],
 * k = 0 .. nt - 1, for n0 <= n < n1.  Each sum adds its terms in the
 * order of k, as a loop of one output at a time does, thus the result
 * is bit-exact with that loop.
 *
 * @param h   the taps
 * @param nt  the number of taps
 * @param x   the input; x[n0 - nt + 1] to x[n1 - 1] must be valid
 * @param y   the output
 * @param n0  the first output
 * @param n1  one after the last output
 */
static void fir_f64(const f64 *h, s16 nt, const f64 *x, f64 *y, s32 n0,
		    s32 n1)
{
	s32 n = n0;
	for (; n + 4 <= n1; n += 4) {
		vec2d a = vec2d_splat(0), b = a;
		for (s16 k = 0; k < nt; k++) {
			const vec2d hk = vec2d_splat(h[k]);
			a = a + hk * vec2d_load(x + n - k);
			b = b + hk * vec2d_load(x + n + 2 - k);
		}
		vec2d_store(y + n, a);
		vec2d_store(y + n + 2, b);
	}
	for (; n < n1; n++) {
		f64 t = 0;
		for (s16 k = 0; k < nt; k++)
			t += h[k] * x[n - k];
		y[n] = t;
	}
}

/* the next Gaussian sample of the simulation's generator rnd, of rms
   sg (Box-Muller, one of each pair) */
static f64 pf_gauss(u32 *rnd, f64 sg)
{
	f64 u1, u2;
	*rnd = *rnd * 1103515245 + 12345;
	u1 = ((*rnd >> 8) + 1.0) / 16777217.0;
	*rnd = *rnd * 1103515245 + 12345;
	u2 = ((*rnd >> 8) + 1.0) / 16777217.0;
	return sg * sqrt(-2 * log(u1)) * cos(2 * M_PI * u2);
}

/**
 * Simulate nsym symbols of the design through ch and G.711.
 *
 * @param M     the modulus
 * @param pts   the lc positive points
 * @param lc    the number of positive points
 * @param nsym  the number of symbols (4096 at most)
 * @param pw    the power of the transmitter, E (w * x)^2 (1 the most).
 *              Without mseg, the simulation stops when the power is
 *              already more than 1: *pw is then more than 1, but not
 *              the full value
 * @param mseg  the mse on the grid; nullptr: only the power (the
 *              channel and the receiver are not simulated)
 * @param stop  stop at this number of symbol errors (0: never)
 * @return      the symbol errors (0 without mseg)
 */
s16 V92Up::pf_sim(s16 M, const s16 *pts, s16 lc, s16 nsym, f64 *pw,
		  f64 *mseg, s16 stop)
{
	/* (the buffers have zeros before symbol 0, so that the filters
	   need no test at the start; each zero term adds nothing) */
	enum { NS = 4096, PAD = V92_CH + V92_PF_W };
	/* (as in train) */
	std::vector<f64> xsv(PAD + NS), tsv(PAD + NS + PAD), rv(NS);
	std::vector<s16> wantv(NS);
	f64 *xs = xsv.data() + PAD, *ts = tsv.data() + PAD, *rs = rv.data();
	s16 *want = wantv.data();
	V92Cpd c;
	u32 rnd = 12345;
	s16 n, k, errs = 0, cnt = 0;
	f64 p = 0;

	if (nsym > NS)
		nsym = NS;
	c.lc[0] = lc;
	for (k = 0; k < lc; k++)
		c.pts[0][k] = pts[k];
	/* the precoder and the prefilter, in blocks of 64 symbols: the
	   power can stop it early */
	for (s16 n0 = 0; n0 < nsym; n0 += 64) {
		const s16 n1 = n0 + 64 < nsym ? n0 + 64 : nsym;
		for (n = n0; n < n1; n++) {
			f64 fb = 0, bestv = 0;
			s16 K, par, best = 0, found = 0, eta, step;
			for (k = 0; k < V92_PF_B; k++)
				fb += pf_b[k] * xs[n - 1 - k];
			rnd = rnd * 1103515245 + 12345;
			K = static_cast<s16>((rnd >> 8) % static_cast<u32>(M));
			rnd = rnd * 1103515245 + 12345;
			par = (rnd >> 16) & 1;
			/* the class's point nearest the feedback (the least
			   output): the class's points are M apart (2M, the
			   class 2K + par, on the trellis frame's 4th
			   symbol), from the first at -lc or above, in
			   ascending order */
			s16 cls = n % 4 == 3 ? 2 * K + par : K;
			step = n % 4 == 3 ? 2 * M : M;
			for (eta = -lc + (cls + lc) % step; eta < lc;
			     eta += step) {
				f64 v = pf_point(&c, eta) - fb;
				if (!found || fabs(v) < fabs(bestv)) {
					best = eta;
					bestv = v;
					found = 1;
				}
			}
			xs[n] = bestv;
			want[n] = best;
		}
		fir_f64(pf_w, V92_PF_W, xs, ts, n0, n1);
		for (n = n0; n < n1; n++)
			p += ts[n] * ts[n];
		/* (p only grows: more than 1 now is more than 1 at the
		   end) */
		if (!mseg && p / nsym > 1)
			break;
	}
	*pw = p / nsym;
	if (!mseg)
		return 0;
	/* the channel: the sample of symbol n at its delay pf_d */
	fir_f64(ch, V92_CH, ts + pf_d + V92_CH_PRE, rs, 64, nsym - 64);
	*mseg = 0;
	for (n = 64; n < nsym - 64; n++) {
		f64 r = rs[n], a, lev;
		s16 lo = 0, hi = 127;
		s32 eta;
		f32 u;
		if (pf_noise > 0)
			r += pf_gauss(&rnd, pf_noise);
		/* our echo (Gaussian here) comes in before the codec and is
		   taken away after it: what is left of it is the codec's
		   quantization of the sum */
		f64 ec = 0;
		if (pf_echo > 0) {
			ec = pf_gauss(&rnd, pf_echo);
			r += ec;
		}
		/* G.711: the nearest level */
		a = fabs(r);
		while (lo < hi) {
			s16 mm = (lo + hi) / 2;
			if (pf_lev[mm] < a)
				lo = mm + 1;
			else
				hi = mm;
		}
		lev = pf_lev[lo];
		if (lo > 0 && a - pf_lev[lo - 1] < lev - a)
			lev = pf_lev[lo - 1];
		/* (with what the canceller leaves of it) */
		if (pf_echo_res > 0)
			ec -= pf_gauss(&rnd, pf_echo_res);
		u = pf_grid(&c, static_cast<f32>(((r < 0 ? -lev : lev) - ec) /
						   pf_cd));
		eta = static_cast<s32>(floorf(u / 2));
		if (eta < -lc)
			eta = -lc;
		if (eta > lc - 1)
			eta = lc - 1;
		*mseg += (u - (2 * eta + 1)) * (u - (2 * eta + 1));
		cnt++;
		if (n % 4 == 3 ? (eta - want[n]) % (2 * M) != 0 :
		    (eta - want[n]) % M != 0)
			errs++;
		if (stop && errs >= stop)
			break;
	}
	*mseg /= cnt;
	return errs;
}

/* whether drn can be had with the design: its points' least gap and
   the grid mse in pf_gap[], pf_mseg[] */
s16 V92Up::pf_rate(s16 drn)
{
	s16 K = 2 * (drn + 17), M, lc, lo = 8, hi = 2048, errs;
	f64 sb = 0, pw, mg;
	s16 pts[V92_LC_MAX];

	pf_gap[drn] = 0;
	M = static_cast<s16>(ceil(pow(2.0, K / 12.0) - 1e-9));
	for (s16 k = 0; k < V92_PF_B; k++)
		sb += fabs(pf_b[k]);
	/* the trellis frame's 4th symbol: classes of 2M, so 2M points at
	   least (as in design(): the ESS modem's precoder goes past
	   M (1 + sum |b|) there, and past the last point it sends 0) */
	lc = static_cast<s16>(ceil(M * (1 + sb))) + 2;
	if (lc < 2 * M)
		lc = 2 * M;
	lc += lc & 1;
	if (lc > V92_LC_MAX)
		return 0;
	/* the widest gap within the power */
	if (!pf_points(lo, lc, pts))
		return 0;
	/* (the bisection needs only the power) */
	pf_sim(M, pts, lc, 1000, &pw, nullptr);
	if (pw > 1)
		return 0;
	while (hi - lo > 8) {
		s16 m = (lo + hi) / 2;
		if (pf_points(m, lc, pts) &&
		    (pf_sim(M, pts, lc, 1000, &pw, nullptr), pw <= 1))
			lo = m;
		else
			hi = m;
	}
	pf_points(lo, lc, pts);
	/* (3 errors refuse the rate: no need to go on) */
	errs = pf_sim(M, pts, lc, 4000, &pw, &mg, 3);
	DSP_TRACE("v92: prefilter %" PRId32 " bit/s: gap %d, %d points, power "
		  "%.2f, %d errors, grid mse %.4f\n",
		  (drn + 17) * INT32_C(8000) / 6, lo, 2 * lc, pw, errs, mg);
	/* a few in 4000 the trellis code takes care of */
	if (errs > 2)
		return 0;
	pf_gap[drn] = static_cast<s16>(lo);
	pf_mseg[drn] = mg;
	return 1;
}

/* the received sample of symbol k (relative to the channel's main tap),
   less what the plain channel still has of the symbols before B1u (in
   TRN2u's modulation) */
f64 V92Up::pf_sample(s32 k)
{
	f64 r = at(buf, pf_eqL + k);
	s32 j = static_cast<s32>(k - pf_s0 + 1);
	if (j < -V92_CH_PRE)
		j = -V92_CH_PRE;
	for (; j <= V92_CH_POST; j++)
		r -= ch[j + V92_CH_PRE] * dring[(k - j) & (V92_DR - 1)];
	return r;
}

/* the analogue modem's transmitter starts anew at symbol r: what the
   line still has of the signal before it is like TRN2u's before B1u,
   its line signal rebuilt from the decisions */
void V92Up::pf_reset(s32 r)
{
	for (s32 m = r - V92_CH_POST - V92_PF_F; m < r; m++) {
		f64 v = 0;
		for (s16 i = 0; i < V92_PF_W && m - i >= pf_s0; i++)
			v += pf_rw[i] * pf_xr[(m - i) & (V92_PF_XR - 1)];
		dring[m & (V92_DR - 1)] = v;
	}
	pf_s0 = r;
	pf_rst = -1;
	DSP_DBG("v92: the analogue modem's transmitter anew at symbol "
		"%" PRId32 "\n", r);
}

/* the receiver takes up the design: its prefilter, precoder and main tap,
   the few taps at the delay from the main tap, and the slip's fit from
   nothing (against this channel) */
void V92Up::pf_rx_take()
{
	copy_array(pf_rw, pf_w);
	copy_array(pf_rb, pf_b);
	pf_rcd = pf_cd;
	zero(pf_f);
	pf_f[V92_PF_F / 2] = 1 / pf_rcd;
	pf_new = 0;
	/* the channel's derivative: band limited, d/dt of the sinc
	   interpolation of its taps */
	for (s16 j = 0; j < V92_CH; j++) {
		f64 d = 0;
		for (s16 m = 0; m < V92_CH; m++)
			if (m != j)
				d += ch[m] * ((j - m) & 1 ? -1.0 : 1.0) / (j - m);
		pf_dch[j] = d;
	}
	sl_uu = sl_ud = sl_dd = sl_ue = sl_de = sl_ee = 0;
	sl_n = 0;
	sl_base = 0;
	sl_gm = 0.02;
}

/* a data symbol decided (its precoder output in pf_xr): the line signal
   (through the prefilter), and the received sample a channel's length
   back against what the channel makes of it.  Forgetting over a second,
   the residual's fit to the channel's output (a gain) and to its
   derivative's (a slip of the analogue modem's timing) */
void V92Up::pf_slip_sample()
{
	f64 v = 0, u = 0, d = 0, e, k;
	const f64 lam = 1 - 1.0 / 8000;

	/* (the ring in two straight parts, the sum in the same order) */
	{
		s32 n = sym - pf_s0 + 1;
		if (n > V92_PF_W)
			n = V92_PF_W;
		const s32 p = sym & (V92_PF_XR - 1);
		const s32 n1 = n < p + 1 ? n : p + 1;
		const f64 *xr = pf_xr + p;
		for (s32 k = 0; k < n1; k++)
			v += pf_rw[k] * xr[-k];
		xr = pf_xr + V92_PF_XR + p;
		for (s32 k = n1 > 0 ? n1 : 0; k < n; k++)
			v += pf_rw[k] * xr[-k];
	}
	pf_ln[sym & (V92_PF_XR - 1)] = v;
	/* the line signal the sample has is all from pf_s0 on, and the
	   decisions are the data's */
	if (sym - V92_CH + 1 < pf_s0 || rn || fpe_rx || pf_new)
		return;
	{
		const s32 p = sym & (V92_PF_XR - 1);
		const s32 n1 = V92_CH < p + 1 ? V92_CH : p + 1;
		const f64 *ln = pf_ln + p;
		for (s32 k = 0; k < n1; k++) {
			u += ch[k] * ln[-k];
			d += pf_dch[k] * ln[-k];
		}
		ln = pf_ln + V92_PF_XR + p;
		for (s32 k = n1; k < V92_CH; k++) {
			u += ch[k] * ln[-k];
			d += pf_dch[k] * ln[-k];
		}
	}
	e = pf_sample(sym - V92_CH_PRE) - u;
	/* the network's codec passes a small change of its input only as
	   far as the noise spreads it across its decision thresholds: the
	   change, as it comes out of the codec */
	k = pf_qslope(u);
	u *= k;
	d *= k;
	sl_uu = lam * sl_uu + u * u;
	sl_ud = lam * sl_ud + u * d;
	sl_dd = lam * sl_dd + d * d;
	sl_ue = lam * sl_ue + u * e;
	sl_de = lam * sl_de + d * e;
	sl_ee = lam * sl_ee + e * e;
	sl_n++;
	if (sl_n == 16000)
		pf_slip_fit(&sl_g1, &sl_tau1, &sl_x1), sl_t1 = sym;
	if (sl_n == 24000)
		sl_base = sl_gm;
	if (sl_n % 8000 == 0) {
		f64 g, t, x;
		if (!pf_slip_fit(&g, &t, &x))
			DSP_TRACE("v92: slip: gain %+.4f, timing %+.5f, residual "
				"%.1f rms, %.0f %% of it explained, grid mse "
				"%.4f\n", g, t, sqrt(sl_ee * (1 - lam)),
				100 * x, dmse_g);
	}
}

/* the slope of the network codec's mean output at its input v, with the
   noise (pf_noise rms, Gaussian, and our echo) before it: its steps at
   the thresholds between the levels, each in as far as the noise
   reaches it */
f64 V92Up::pf_qslope(f64 v) const
{
	f64 a = fabs(v), k = 0,
		sg = sqrt(pf_noise * pf_noise + pf_echo * pf_echo);
	if (sg < 0.5)
		sg = 0.5;
	s16 j;

	/* the thresholds within 5 sigma on either side (and the one at
	   zero, between -L0 and L0).  pf_lev is ascending, so the
	   thresholds are: only those near a (term 1) and those below
	   5 sigma - a (term 2) can count; found by bisection, with a
	   sigma's slack, and the terms still tested and added in order */
	auto thr = [this](s16 i) {
		return (static_cast<s32>(pf_lev[i]) + pf_lev[i + 1]) / 2.0;
	};
	auto first = [&thr](f64 t) {         /* first i: thr(i) >= t */
		s16 lo = 0, hi = 127;
		while (lo < hi) {
			s16 mid = static_cast<s16>((lo + hi) / 2);
			if (thr(mid) < t)
				lo = static_cast<s16>(mid + 1);
			else
				hi = mid;
		}
		return lo;
	};
	const s16 j_lo = first(a - 6 * sg), j_hi = first(a + 6 * sg),
		j_zero = first(6 * sg - a);
	for (j = 0; j < 127; j++) {
		if (j >= j_zero && j < j_lo) {
			j = static_cast<s16>(j_lo - 1);
			continue;
		}
		if (j >= j_zero && j >= j_hi)
			break;
		f64 b = (static_cast<s32>(pf_lev[j]) + pf_lev[j + 1]) /
			2.0,
			z = (b - a) / sg;
		if (fabs(z) < 5)
			k += (pf_lev[j + 1] - pf_lev[j]) * exp(-z * z / 2);
		z = (b + a) / sg;
		if (z < 5)
			k += (pf_lev[j + 1] - pf_lev[j]) * exp(-z * z / 2);
	}
	if (pf_lev[0] > 0 && a / sg < 5)
		k += 2 * pf_lev[0] * exp(-a * a / (2 * sg * sg));
	k /= sg * sqrt(2 * M_PI);
	return k > 1.5 ? 1.5 : k;
}

/* the fit: the channel's gain and the slip (in samples), and how much of
   the residual's power they take away */
s16 V92Up::pf_slip_fit(f64 *gain, f64 *tau, f64 *expl)
{
	f64 det = sl_uu * sl_dd - sl_ud * sl_ud;
	if (sl_n < 8000 || det <= 0 || sl_ee <= 0)
		return -1;
	*gain = (sl_ue * sl_dd - sl_de * sl_ud) / det;
	*tau = (sl_de * sl_uu - sl_ue * sl_ud) / det;
	*expl = (*gain * sl_ue + *tau * sl_de) / sl_ee;
	return 0;
}

/* the design for the slip: the channel as it is now (the fit's gain and
   slip on it), the prefilter for it at the same delay, and its
   precoder; the receiver keeps the old ones until B1u */
s16 V92Up::pf_slip_design()
{
	f64 g, t, x, hh = 0, resid, sb = 0;
	f64 ch0[V92_CH];
	s16 j;

	if (pf_slip_fit(&g, &t, &x))
		return -1;
	/* the fit is a second behind (its forgetting), and B1u some 3000
	   symbols ahead: the slip then, at its rate since 2 s into the
	   design */
	if (sym - sl_t1 > 8000)
		t += (t - sl_tau1) / (sym - sl_t1) * (8000 + 3000);
	copy_array(ch0, ch);
	for (j = 0; j < V92_CH; j++) {
		ch[j] = (1 + g) * ch[j] + t * pf_dch[j];
		hh += ch[j] * ch[j];
	}
	if (pf_filter(1e-3 + pf_noise * pf_noise / hh, &resid, pf_d) ||
	    pf_quant()) {
		copy_array(ch, ch0);
		copy_array(pf_w, pf_rw);
		copy_array(pf_b, pf_rb);
		pf_cd = pf_rcd;
		return -1;
	}
	for (j = 0; j < V92_PF_B; j++)
		sb += fabs(pf_b[j]);
	pf_new = 1;
	pf_new_at = -1;
	DSP_DBG("v92: the prefilter for a slip of %+.5f (gain %+.4f, %.0f %% "
		"of the residual): delay %d, interference %.1f dB, sum |b| "
		"%.2f, G %.6f\n", t, g, 100 * x, pf_d, 10 * log10(resid), sb,
		pf_g);
	return 0;
}

/* with the prefilter: the margin to hold the line to is what B1u and
   the first data had (the simulation's mse is only a guide) */
void V92Up::pf_margin()
{
	if (!pf_on)
		return;
	f64 m = dmse_g > pf_mseg[cpd.drn] ? dmse_g : pf_mseg[cpd.drn];
	margin_used = m > 0 ? 1 / m : 1e3;
	DSP_DBG("v92: grid mse %.4f (simulated %.4f): margin %.1f\n", dmse_g,
		pf_mseg[cpd.drn], margin_used);
}

/* CPd for drn with the prefilter, from pf_rate(drn)'s gap for the
   precoder as it is (pf_b); its gap, or -1 (c untouched) when the points
   don't fit: more than V92_LC_MAX, or the levels run out at the gap (a
   gap pf_rate() found for another precoder) */
s16 V92Up::pf_cpd(V92Cpd *c, s16 drn)
{
	s16 K = 2 * (drn + 17), M, lc, j;
	f64 sb = 0;
	s16 pts[V92_LC_MAX];

	M = static_cast<s16>(ceil(pow(2.0, K / 12.0) - 1e-9));
	for (j = 0; j < V92_PF_B; j++)
		sb += fabs(pf_b[j]);
	lc = static_cast<s16>(ceil(M * (1 + sb))) + 2;
	if (lc < 2 * M)
		lc = 2 * M;
	lc += lc & 1;
	s16 gap = pf_gap[drn];
	if (lc > V92_LC_MAX || !gap || !pf_points(gap, lc, pts))
		return -1;
	s16 ack = c->ack;
	zero(*c);
	c->ack = ack;
	c->drn = drn;
	for (j = 0; j < 12; j++)
		c->M[j] = M;
	/* z1 and p2 unused, 4 taps (the original library's sections are
	   of a multiple of 4 taps, and none fails) */
	c->len[0] = 4;
	c->len[1] = V92_PF_B;
	c->len[2] = V92_PF_W;
	c->len[3] = 4;
	fit_sections(c);
	for (j = 0; j < V92_PF_B; j++)
		c->coef[1][j] = pf_p1[j];
	for (j = 0; j < V92_PF_W; j++)
		c->coef[2][j] = pf_z2[j];
	c->g = pf_g;
	c->ncon = 1;
	c->lc[0] = lc;
	for (j = 0; j < lc; j++)
		c->pts[0][j] = pts[j];
	c->trellis = 2;
	if (env("DSP_V92_TRELLIS"))
		c->trellis = env_int("DSP_V92_TRELLIS") == 16 ? 0 :
			env_int("DSP_V92_TRELLIS") == 32 ? 1 : 2;
	return gap;
}

/* the prefilter and precoder as CPd says them: G (4 G in Q0.16), z2
   (Q0.15), p1 (Q1.14), and pf_w, pf_b, pf_cd as they come out of them */
s16 V92Up::pf_quant()
{
	f64 mx = 0;
	s16 i, j;
	s32 g4;

	for (i = 0; i < V92_PF_W; i++)
		if (fabs(pf_w[i]) > mx)
			mx = fabs(pf_w[i]);
	g4 = static_cast<s32>(ceil(4 * mx * 65536 * 1.0001));
	if (g4 < 1 || g4 > 65535)
		return -1;
	pf_g = g4 / (4 * 65536.0);
	for (i = 0; i < V92_PF_W; i++) {
		long q = lrint(pf_w[i] / pf_g * 32768);
		q = q > 32767 ? 32767 : q < -32768 ? -32768 : q;
		pf_z2[i] = static_cast<s16>(q);
		pf_w[i] = pf_g * q / 32768;
	}
	/* the response with them, and the precoder for it */
	s16 kd = pf_d + V92_CH_PRE;
	f64 c[V92_CH + V92_PF_W];
	for (s16 k = 0; k < V92_CH + V92_PF_W - 1; k++) {
		c[k] = 0;
		for (i = 0; i < V92_PF_W; i++)
			if (k - i >= 0 && k - i < V92_CH)
				c[k] += ch[k - i] * pf_w[i];
	}
	pf_cd = c[kd];
	for (j = 0; j < V92_PF_B; j++) {
		long q = lrint(-c[kd + 1 + j] / pf_cd * 16384);
		q = q > 32767 ? 32767 : q < -32768 ? -32768 : q;
		pf_p1[j] = static_cast<s16>(q);
		pf_b[j] = -q / 16384.0;
	}
	return 0;
}

/**
 * The next part of the design with the prefilter (pfj): the fit of the
 * channel, then the prefilter and the precoder, then V92_PF_RATES rates
 * at most, from the top, until one has its points.
 *
 * @return  the next part, or the end (V92_PFJ_YES or V92_PFJ_NO)
 */
s16 V92Up::pf_part()
{
	f64 hh = 0, resid, sb = 0;
	s16 i, j, tried;

	for (j = 0; j < V92_CH; j++)
		hh += ch[j] * ch[j];
	switch (pfj) {
	case V92_PFJ_FIT:
		pf = 0;
		if (!pf_ok || ia.lmax < V92_PF_W ||
		    ia.ltot < 8 + V92_PF_B + V92_PF_W)
			return pfj = V92_PFJ_NO;
		for (i = 0; i < 128; i++)
			pf_lev[i] = static_cast<s16>(v90_ucode_linear(alaw, i));
		for (i = 1; i < 128; i++)
			for (j = i; j > 0 && pf_lev[j] < pf_lev[j - 1]; j--) {
				s16 t = pf_lev[j];
				pf_lev[j] = pf_lev[j - 1];
				pf_lev[j - 1] = t;
			}
		if (ch_fit(&pfj_e2, &pfj_q2))
			return pfj = V92_PFJ_NO;
		/* the noise beyond G.711's, and the channel estimate's own
		   error (as much again per tap as the fit's error over its
		   symbols) */
		pf_noise = sqrt((pfj_e2 > pfj_q2 ? pfj_e2 - pfj_q2 : 0) +
				pfj_q2 * V92_CH / (V92_PF_FIT - V92_CH));
		return pfj = V92_PFJ_FILTER;
	case V92_PFJ_FILTER:
		if (pf_filter(1e-3 + pf_noise * pf_noise / hh, &resid) ||
		    pf_quant())
			return pfj = V92_PFJ_NO;
		for (j = 0; j < V92_PF_B; j++)
			sb += fabs(pf_b[j]);
		DSP_DBG("v92: channel: SNR %.1f dB (G.711's alone %.1f dB, "
			"noise %.1f rms, our echo %.0f rms); prefilter delay "
			"%d, interference %.1f dB, sum |b| %.2f, G %.6f\n",
			10 * log10(hh / pfj_e2), 10 * log10(hh / pfj_q2),
			pf_noise, pf_echo, pf_d, 10 * log10(resid), sb, pf_g);
		pfj_drn = pfj_fix >= 0 ? 19 : V92_DRN_MAX;
		return pfj = V92_PFJ_RATES;
	case V92_PFJ_RATES:
		for (tried = 0; tried < V92_PF_RATES && pfj_drn >= 1;
		     pfj_drn--) {
			const s16 d = pfj_drn;
			if (up_mask && !((up_mask >> (d - 1)) & 1))
				continue;
			if (pfj_fix >= 0 && d != pfj_fix)
				continue;
			tried++;
			if (pf_rate(d))
				return pfj = pf_found(d);
		}
		if (pfj_drn < 1)
			return pfj = V92_PFJ_NO;
		return pfj;
	default:
		return pfj;
	}
}

/**
 * The end of the design with the prefilter: CPd for the rate it found.
 *
 * @param drn  the rate, which pf_rate() accepted
 * @return     V92_PFJ_YES, or V92_PFJ_NO when the points do not fit
 */
s16 V92Up::pf_found(s16 drn)
{
	if (pf_cpd(&cpd, drn) < 0)
		return V92_PFJ_NO;
	pf = 1;
	margin_used = pf_mseg[drn] > 0 ? 1 / pf_mseg[drn] : 1e3;
	DSP_DBG("v92: CPd: %" PRId32 " bit/s, M %d, %d points (gap %d, to "
		"%" PRId32 "), G %.6f, prefilter of %d taps, precoder of %d, "
		"%d state trellis\n", (drn + 17) * INT32_C(8000) / 6,
		cpd.M[0], 2 * cpd.lc[0], pf_gap[drn],
		cpd.pts[0][cpd.lc[0] - 1], cpd.g, V92_PF_W, V92_PF_B,
		16 << cpd.trellis);
	return V92_PFJ_YES;
}

/**
 * The design with the prefilter, all of its parts at once.
 *
 * @param fix  the rate asked for (drn), -1 none
 * @return     1 when our CPd has the prefilter, 0 when there is none
 *             (the receiver's feed forward taps then)
 */
s16 V92Up::pf_design(s16 fix)
{
	pfj_fix = fix;
	pfj = V92_PFJ_FIT;
	while (pfj < V92_PFJ_YES)
		pf_part();
	const s16 yes = pfj == V92_PFJ_YES;
	pfj = V92_PFJ_IDLE;
	return yes;
}

/* the next sequence to send into seq, in whole frames of D bits: CPd
   for cpd_ (a fast parameter exchange's, or ours, designed first if
   there is none yet or a new one is due), SUVd otherwise; ack its
   acknowledge bit */
void V92Up::make_seq(s16 cpd_, s16 ack)
{
	if (cpd_ && fpe) {
		cpd_fpe.ack = ack;
		seq_len = cpd_fpe.build(seq, D);
		cpd_sent++;
		cpd_at = 0;
	} else if (cpd_) {
		if (design_due())
			design();
		cpd_new = 0;
		cpd.ack = ack;
		seq_len = cpd.build(seq, D);
		cpd_sent++;
		cpd_at = 0;
	} else
		seq_len = v92_suv_build(seq, ack, D);
	seq_pos = 0;
	seq_ack = ack;
	seq_cpd = cpd_;
}

/* PcmFrames' hooks (the frames of D bits the encoder takes): after Rd,
   TRN2d and the rest on CPt's constellations; after Rf the data mode
   modulation, from cleared scrambler, signs and shaping filter */
void V92Up::fs_reinit(V90Tx *t)
{
	if (rn_tx_init) {
		rn_tx_init = 0;
		D = cpt.drn + 8;
		t->enc.init(&cpt, D, t->lin);
	}
	if (fpe_tx_init) {
		fpe_tx_init = 0;
		D = cpu.drn + 20;
		t->enc.init(&cpu, D, t->lin);
	}
}

/* CPu's: B1d and data */
const V90Cp *V92Up::fs_data_cp()
{
	return &cpu;
}

/* SUVd after TRN2d; then CPd once SUVu came (again if its
   acknowledgement does not), else SUVd again */
void V92Up::fs_seq_next(s16 first)
{
	if (first)
		make_seq(0, got_cpu);
	else if (got_suvu && !rn_silence &&
		 (!cpd_sent || (!got_ack && cpd_at > 400)) &&
		 /* the prefilter's design wants more of TRN2u (and SUVu
		    and CPu, which come in its modulation) */
		 (cpd_sent || !pf_ok || rx != V92R_TRN2 ||
		  sym - e2u_sym > V92_PF_FIT + 32) &&
		 /* (and its design in parts is ready) */
		 design_ready())
		make_seq(1, got_cpu);
	else
		/* with a silent period asked for: SUVd' (no CP before
		   it) */
		make_seq(0, rn_silence ? 1 : got_cpu);
}

/* CPd's: a frame of it went out */
void V92Up::fs_seq_frame()
{
	cpd_at++;
}

/* CPd's: the remote acknowledged ours (or its E came) */
bool V92Up::fs_acked()
{
	return got_ack || got_e2u;
}

/* CPd's: Ed begins */
void V92Up::fs_to_ed()
{
	DSP_DBG("v92: Ed\n");
}

/* Ed, then silence (9.8.1.1.3) */
bool V92Up::fs_silence()
{
	return rn_silence;
}

/* data mode: the link's data bits */
void V92Up::fs_data(unsigned char *b, s16 n)
{
	link.get(b, n);
}

/* the transmitter's and the call's steps, once a sample (tstep): after
   Ja, Sd to Jd, Jp and Jp' at Su's reversals, DIL until CPt, then
   phase 4 (TRN2d, SUVd, CPd, Ed, B1d) and data through V.90's encoder;
   the connect after B1u, then renegotiations and fast parameter
   exchanges (8), the tests and the timeouts.  Returns a V92_ event */
s16 V92Up::tx_step()
{
	if (ta_blocks >= 10) {
		DSP_DBG("v92: tone A\n");
		return V92_RETRAIN;
	}
	switch (tstep) {
	case 0:
		if (got_ja) {
			tstep = 1;
			tstep_at = n;
		}
		break;
	case 1:
		/* the analogue modem stops Ja when it hears Sd */
		if (n - tstep_at >= 400) {
			tx.dil = dil;
			tx.trn1d_len = 8000;
			tx.segment(V90_SD);
			tstep = 2;
		}
		break;
	case 2:
		/* Su, Su-bar, Su: Jp */
		if (revs >= 2) {
			tx.end_jd();
			tstep = 3;
		}
		break;
	case 3:
		/* Su-bar: Jp', DIL or SCR */
		if (revs >= 3) {
			tx.end_jd();
			tstep = 4;
		}
		break;
	case 4:
		if (got_cpt) {
			tx.end_dil();
			tstep = 5;
		}
		break;
	case 5:
		if (tx.next) {
			D = cpt.drn + 8;
			if (tx.enc.init(&cpt, D, tx.lin)) {
				DSP_DBG("v92: CPt does not fit\n");
				return V92_FAIL;
			}
			tx.get_frame = pcm_frame_cb;
			tx.ctx = this;
			fmode = PCM_TRN;
			fcount = 0;
			tx.segment(V90_RI);
			tstep = 6;
		}
		break;
	case 6:
		if (got_e1u) {
			tx.end_ri();
			tstep = 7;
		}
		break;
	case 7:
		if (b1_bad) {
			DSP_DBG("v92: B1u does not come through\n");
			return V92_FAIL;
		}
		if (fmode == PCM_DATA && rx == V92R_DATA && dframes > 48 &&
		    !connected) {
			connected = 1;
			connect_n = rn_last = n;
			pf_margin();
			/* test: DSP_V92_RENEG=<ms>[:<drn>], our own
			   renegotiation that far into data (to that rate);
			   DSP_V92_FPE=<ms>[:<drn>], our own fast parameter
			   exchange.  (Read once here, not at every sample) */
			const char *e = env("DSP_V92_RENEG");
			if (!rn_test_at && e) {
				int ms = 0, d_ = 0;
				sscanf(e, "%d:%d", &ms, &d_);
				rn_test_at = connect_n + 8L * ms;
				rn_drn = d_;
			}
			e = env("DSP_V92_FPE");
			if (!fpe_test_at && e) {
				int ms = 0, d_ = 0;
				sscanf(e, "%d:%d", &ms, &d_);
				fpe_test_at = connect_n + 8L * ms;
				fpe_drn = d_;
			}
			DSP_DBG("v92: connect %" PRId32 "/%" PRId32 "\n",
				(cpu.drn + 20) * INT32_C(8000) / 6,
				(cpd.drn + 17) * INT32_C(8000) / 6);
			return V92_CONNECT;
		}
		if (!connected)
			break;
		/* test: our own renegotiation (DSP_V92_RENEG, read at the
		   connect above) */
		if (rn_test_at > 0 && n >= rn_test_at && !renegs &&
		    rx == V92R_DATA) {
			rn_test_at = -1;
			rn_req = 1;
		}
		/* test: our own fast parameter exchange (DSP_V92_FPE) */
		if (fpe_test_at > 0 && n >= fpe_test_at && !fpe &&
		    !fpe_req && rx == V92R_DATA && !rn) {
			fpe_test_at = -1;
			fpe_req = 1;
		}
		/* a fast parameter exchange: the analogue modem's (after
		   RM'), or ours */
		if ((fpe_rx >= 2 || fpe_req) && !fpe_rf && rx == V92R_DATA) {
			fpe_tx_start();
			break;
		}
		/* the analogue modem's (after its Ru-bar), or ours */
		if (rx == V92R_RN_WAIT || (rn_req && rx == V92R_DATA))
			rn_tx_start();
		break;
	case 8:
		/* renegotiation: as in phase 4 */
		if (!rn_sent && rx == V92R_RN_WAIT)
			rn_tx_start();
		/* after the silence: Rt (training constellations), Rt-bar,
		   SUVd and phase 4 (9.8.1.1.4) */
		if (fmode == PCM_SIL && rn_suv2 && tx.seg == V90_SILENCE &&
		    tx.sym % 6 == 0) {
			s16 k;
			DSP_DBG("v92: Rt\n");
			for (k = 0; k < 6; k++)
				tx.rd_code[k] = tx.enc.ucode[k][0];
			tx.segment(V90_RD);
			rn_silence = rn_wait_suv2 = rn_suv2 = 0;
			rn_tx_init = 1;
			fmode = PCM_SEQ;
			fcount = 0;
			ack_sent = cpd_sent = 0;
			cpd_new = 1;
			got_suvu = 1;
			got_cpu = got_ack = got_e2u = 0;
			make_seq(0, 0);
		}
		if (b1_bad) {
			DSP_DBG("v92: B1u does not come through\n");
			return V92_FAIL;
		}
		if (fpe && !fpe_rf && fpe_rx >= 2 && rx == V92R_DATA)
			fpe_tx_start();
		/* our Rf with no RM a second after it (the HSF modem has
		   none): a renegotiation instead, and from now on */
		if (fpe && fpe_rf && !fpe_rx && rx == V92R_DATA &&
		    n - fpe_at > 8000) {
			DSP_DBG("v92: no RM: no fast parameter exchange, a "
				"renegotiation instead\n");
			fpe_none = 1;
			fpe = fpe_rf = fpe_req = fpe_slip = fpe_tx_init = 0;
			fpe_sw = fpe_early = 0;
			pf_new = 0;
			rn_tx_start();
		}
		if (fmode == PCM_DATA && rx == V92R_DATA && rn_rxd &&
		    dframes > 48) {
			if (fpe) {
				fpes++;
				DSP_DBG("v92: fast parameter exchange %d "
					"done\n", fpes);
			} else
				renegs++;
			s16 slip_fpe = fpe_slip;
			if (fpe_slip)
				slips++;
			fpe = fpe_rf = fpe_req = fpe_slip = 0;
			rn = rn_req = rn_sent = 0;
			rn_low = rn_high = 0;
			rn_last = n;
			tstep = 7;
			DSP_DBG("v92: renegotiated %" PRId32 "/%" PRId32 "\n",
				(cpu.drn + 20) * INT32_C(8000) / 6,
				(cpd.drn + 17) * INT32_C(8000) / 6);
			/* (after one for the slip, the margin of the
			   design) */
			if (!slip_fpe)
				pf_margin();
			return V92_RENEG;
		}
		/* a fast parameter exchange takes half a second (a second
		   more when it is ours): one that does not end in 3 s (the
		   analogue modem's E2u not found) goes to a retrain.
		   (Held for the 25 s of a renegotiation, the link layer
		   got no answer to 5 polls and released the call) */
		if (fpe && n - rn_at > 8000L * 3) {
			DSP_DBG("v92: fast parameter exchange timeout (rx "
				"%d, its part %d)\n", rx, fpe_rx);
			if (lose_e2u)
				e2u_lost = true;
			lose_e2u = 0;
			return V92_FAIL;
		}
		if (n - rn_at > 8000L * 25) {
			DSP_DBG("v92: renegotiation timeout (rx %d)\n", rx);
			return V92_FAIL;
		}
		break;
	}
	if (!connected && n > 8000L * 40) {
		DSP_DBG("v92: start-up timeout (tx %d, rx %d)\n", tstep, rx);
		return V92_FAIL;
	}
	return V92_NONE;
}

/* the start, after an INFO1a (ia_) that asks for PCM upstream: alaw_
   the network's law, fclock and fbase the symbol clock for V.90's
   transmitter (see V90Tx); the receiver waits for Ru */
void V92Up::init(s16 alaw_, const V92Info1a *ia_, const s32 *fclock,
		 s32 fbase)
{
	reinit(*this);
	trn_ref_init();
	alaw = alaw_;
	ia = *ia_;
	tx.init(alaw_, ia.uinfo);
	tx.v92 = 1;
	/* back to the phase of the first TRN1u after Su-bar's half
	   symbol */
	tx.jp_frac = 0x8000;
	tx.fclock = fclock;
	tx.fbase = fbase;
	rx = V92R_RU;
	fr.init(SyncFrames::DIL92);
	ta_g.init(2400, 64, 8000);
	pf_ok = env_on("DSP_V92_PREFILTER");
	slip_ok = env_on("DSP_V92_SLIP");
	pf_parts = env_on("DSP_V92_PF_PARTS");
	/* test: DSP_V92_LOSE_E2U=1, the E2u of the first fast parameter
	   exchange of the process is not seen (not again after the
	   retrain that follows) */
	lose_e2u = env("DSP_V92_LOSE_E2U") != nullptr && !e2u_lost;
	DSP_DBG("v92: PCM upstream: filter sections %d, coefficients %d "
		"(%d each), MD %d, UINFO %d\n", ia.sections, ia.ltot, ia.lmax,
		ia.md, ia.uinfo);
}

/* a network sample: x the one received, *y the one to send (both
   linear); returns a V92_ event */
s16 V92Up::sample(s16 x, s16 *y)
{
	s16 ev;
	rx_sample(static_cast<f32>(x));
	ev = tx_step();
	*y = tx.sample();
	n++;
	return ev;
}

} // namespace dsp
